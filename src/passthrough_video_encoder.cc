#include "passthrough_video_encoder.h"

#include <algorithm>
#include <cctype>
#include <utility>

#include "api/video/encoded_image.h"
#include "modules/video_coding/include/video_codec_interface.h"
#include "modules/video_coding/include/video_error_codes.h"
#include "rtc_base/logging.h"
#include "rtc_encoded_relay_control.h"
#include "rtc_video_frame_impl.h"

namespace libwebrtc {

namespace {

bool IsH264(const webrtc::SdpVideoFormat& format) {
  std::string name = format.name;
  std::transform(name.begin(), name.end(), name.begin(),
                 [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return name == "h264";
}

bool HasFormat(const std::vector<webrtc::SdpVideoFormat>& formats,
               bool (*predicate)(const webrtc::SdpVideoFormat&)) {
  return std::any_of(formats.begin(), formats.end(), predicate);
}

// Add every format that this factory wraps in a passthrough encoder. Both the
// signaling list (`GetSupportedFormats`) and the sender-side selection list
// (`GetImplementations`, read by `SelectSendVideoCodecs`) have to contain them.
// Otherwise the SDP does not offer the H.264 passthrough format and the sender
// cannot pick it.
std::vector<webrtc::SdpVideoFormat> AppendPassthroughFormats(
    std::vector<webrtc::SdpVideoFormat> formats) {
  if (!HasFormat(formats, IsH264)) {
    formats.emplace_back(
        "H264", webrtc::CodecParameterMap{{"profile-level-id", "42e01f"},
                                           {"packetization-mode", "1"},
                                           {"level-asymmetry-allowed", "1"}});
    formats.emplace_back(
        "H264", webrtc::CodecParameterMap{{"profile-level-id", "640c1f"},
                                           {"packetization-mode", "1"},
                                           {"level-asymmetry-allowed", "1"}});
  }
  return formats;
}

RTCEncodedVideoCodec ToRelayCodec(webrtc::VideoCodecType type) {
  switch (type) {
    case webrtc::kVideoCodecH264:
      return RTCEncodedVideoCodec::kH264;
    default:
      return RTCEncodedVideoCodec::kUnknown;
  }
}

const char* CodecName(webrtc::VideoCodecType /*type*/) {
  return "PassthroughH264";
}

constexpr uint64_t kSummaryIntervalFrames = 300;
constexpr int64_t kSummaryIntervalNtpMs = 5000;

}  // namespace

PassthroughVideoEncoder::PassthroughVideoEncoder(
    std::unique_ptr<webrtc::VideoEncoder> fallback,
    webrtc::VideoCodecType codec_type)
    : fallback_(std::move(fallback)), codec_type_(codec_type) {}

PassthroughVideoEncoder::~PassthroughVideoEncoder() = default;

int PassthroughVideoEncoder::InitEncode(
    const webrtc::VideoCodec* codec_settings,
    const webrtc::VideoEncoder::Settings& settings) {
  if (!codec_settings || codec_type_ != webrtc::kVideoCodecH264 ||
      codec_settings->codecType != codec_type_) {
    return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
  }
  if (fallback_initialized_ && fallback_) {
    fallback_->Release();
  }
  fallback_initialized_ = false;

  codec_settings_ = *codec_settings;
  encoder_settings_ = settings;
  decided_ = false;
  passthrough_ = false;
  // Passthrough forwards a single H.264 stream. A simulcast configuration can
  // only be served by the wrapped encoder, so choose fallback now and
  // initialize it eagerly; InitEncode must accept simulcast for camera and
  // desktop H.264 streams.
  if (codec_settings_.numberOfSimulcastStreams > 1) {
    decided_ = true;
    passthrough_ = false;
  }
  wait_for_keyframe_ = true;
  key_frame_request_sent_ = false;
  last_frame_ntp_ms_ = -1;
  last_source_sequence_ = 0;
  logged_wait_for_keyframe_ = false;
  wait_reason_ = "init";
  dropped_while_waiting_ = 0;
  has_last_rtp_ts_ = false;
  last_rtp_ts_ = 0;
  max_rtp_delta_ticks_ = 0;
  stats_in_ = 0;
  stats_encoded_ = 0;
  stats_key_ = 0;
  stats_drop_wait_ = 0;
  stats_send_err_ = 0;
  stats_seq_gaps_ = 0;
  stats_ntp_gaps_ = 0;
  stats_kf_req_ = 0;
  last_summary_in_ = 0;
  last_summary_ntp_ms_ = -1;
  if (decided_ && !passthrough_ && !InitFallback()) {
    return WEBRTC_VIDEO_CODEC_ERROR;
  }
  return WEBRTC_VIDEO_CODEC_OK;
}

int32_t PassthroughVideoEncoder::RegisterEncodeCompleteCallback(
    webrtc::EncodedImageCallback* callback) {
  callback_ = callback;
  if (fallback_initialized_ && fallback_) {
    fallback_->RegisterEncodeCompleteCallback(callback);
  }
  return WEBRTC_VIDEO_CODEC_OK;
}

int32_t PassthroughVideoEncoder::Release() {
  if (fallback_initialized_ && fallback_) {
    fallback_->Release();
  }
  fallback_initialized_ = false;
  decided_ = false;
  passthrough_ = false;
  return WEBRTC_VIDEO_CODEC_OK;
}

int32_t PassthroughVideoEncoder::Encode(
    const webrtc::VideoFrame& frame,
    const std::vector<webrtc::VideoFrameType>* frame_types) {
  if (!callback_) {
    return WEBRTC_VIDEO_CODEC_UNINITIALIZED;
  }

  // Read for the log only. A KEY request here comes from viewer PLI/FIR or
  // `setParameters`; it does not prove a hole in this pipeline, so it does
  // not arm the key frame wait (see EncodePassthrough).
  if (frame_types) {
    for (webrtc::VideoFrameType type : *frame_types) {
      if (type == webrtc::VideoFrameType::kVideoFrameKey) {
        ++requested_key_frames_;
        RTC_LOG(LS_INFO) << CodecName(codec_type_)
                         << " key frame request #" << requested_key_frames_;
      }
    }
  }

  const auto* encoded = dynamic_cast<const EncodedVideoFrameBuffer*>(
      frame.video_frame_buffer().get());
  if (!decided_) {
    decided_ = true;
    passthrough_ = encoded != nullptr;
  }

  if (passthrough_) {
    if (codec_settings_.numberOfSimulcastStreams > 1) {
      RTC_LOG(LS_WARNING) << CodecName(codec_type_)
                          << " does not support simulcast; rejecting "
                             "passthrough stream";
      return WEBRTC_VIDEO_CODEC_ERR_SIMULCAST_PARAMETERS_NOT_SUPPORTED;
    }
    if (!encoded || encoded->codec() != ToRelayCodec(codec_type_)) {
      return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
    }
    return EncodePassthrough(frame, *encoded);
  }

  if (encoded) {
    // Simulcast selected the fallback at InitEncode, but an encoded frame
    // arrived: the wrapped encoder cannot consume kNative encoded buffers.
    RTC_LOG(LS_WARNING) << CodecName(codec_type_)
                        << " got an encoded frame while configured for "
                           "simulcast fallback; dropping";
    if (codec_settings_.numberOfSimulcastStreams > 1) {
      return WEBRTC_VIDEO_CODEC_ERR_SIMULCAST_PARAMETERS_NOT_SUPPORTED;
    }
    return WEBRTC_VIDEO_CODEC_ERR_PARAMETER;
  }
  if (!InitFallback()) {
    return WEBRTC_VIDEO_CODEC_ERROR;
  }
  return fallback_->Encode(frame, frame_types);
}

int32_t PassthroughVideoEncoder::EncodePassthrough(
    const webrtc::VideoFrame& frame,
    const EncodedVideoFrameBuffer& encoded) {
  ++stats_in_;
  const bool is_key_frame = encoded.is_key_frame();
  const uint32_t rtp_ts = frame.rtp_timestamp();

  if (has_last_rtp_ts_) {
    const uint32_t delta = rtp_ts - last_rtp_ts_;
    if (delta <= 0x80000000u && delta > max_rtp_delta_ticks_) {
      max_rtp_delta_ticks_ = delta;
    }
  }
  last_rtp_ts_ = rtp_ts;
  has_last_rtp_ts_ = true;

  const int64_t ntp_time_ms = frame.ntp_time_ms();
  int64_t ntp_delta_ms = 0;
  const bool ntp_gap = ntp_time_ms > 0 && last_frame_ntp_ms_ > 0 &&
                       (ntp_delta_ms = ntp_time_ms - last_frame_ntp_ms_) > 500;
  if (ntp_time_ms > 0) {
    last_frame_ntp_ms_ = ntp_time_ms;
  }

  // Viewer PLI/FIR and `setParameters` reach this encoder as a KEY request
  // in `frame_types`. That asks for a key frame; it is not evidence that a
  // frame went missing before this encoder, so it must not stop deltas: the
  // WHIP receiver may ignore the request and every request would freeze the
  // stream until the next natural key frame. Only a hole proven by an
  // upstream source_sequence gap, a >500 ms NTP jump, or a send error arms
  // the wait.
  const uint64_t seq = encoded.source_sequence();
  bool seq_gap = false;
  uint64_t expected_seq = 0;
  uint64_t missed_frames = 0;
  if (seq > 0) {
    if (last_source_sequence_ > 0 && seq != last_source_sequence_ + 1) {
      seq_gap = true;
      expected_seq = last_source_sequence_ + 1;
      missed_frames =
          seq > last_source_sequence_ ? (seq - last_source_sequence_ - 1) : 0;
    }
    last_source_sequence_ = seq;
  }

  if (is_key_frame) {
    if (wait_for_keyframe_) {
      RTC_LOG(LS_INFO) << CodecName(codec_type_)
                       << " key frame received (size=" << encoded.data().size()
                       << " rtp_ts=" << rtp_ts << " seq=" << seq
                       << "); resumed after dropping " << dropped_while_waiting_
                       << " deltas (reason=" << wait_reason_ << ")";
    }
    wait_for_keyframe_ = false;
    key_frame_request_sent_ = false;
    logged_wait_for_keyframe_ = false;
    dropped_while_waiting_ = 0;
    wait_reason_ = "none";
  } else {
    if (!wait_for_keyframe_ && (seq_gap || ntp_gap)) {
      // A gap in the upstream sequence or a long NTP pause means a frame was
      // dropped before this encoder. Forwarding the next delta would reference
      // a frame that was never sent.
      wait_for_keyframe_ = true;
      logged_wait_for_keyframe_ = true;
      if (seq_gap) {
        ++stats_seq_gaps_;
        wait_reason_ = "seq_gap";
        RTC_LOG(LS_INFO) << CodecName(codec_type_)
                         << " waiting for key frame (reason=seq_gap expected="
                         << expected_seq << " got=" << seq
                         << " missed=" << missed_frames << ")";
      } else {
        ++stats_ntp_gaps_;
        wait_reason_ = "ntp_gap";
        RTC_LOG(LS_INFO) << CodecName(codec_type_)
                         << " waiting for key frame (reason=ntp_gap delta_ms="
                         << ntp_delta_ms << ")";
      }
    }
    if (wait_for_keyframe_ && !key_frame_request_sent_) {
      // Ask the sender for a key frame once per wait episode, including the
      // initial wait after InitEncode.
      key_frame_request_sent_ = true;
      ++stats_kf_req_;
      encoded.RequestKeyFrame();
    }
  }
  if (wait_for_keyframe_ && !is_key_frame) {
    ++dropped_while_waiting_;
    ++stats_drop_wait_;
    if (!logged_wait_for_keyframe_) {
      logged_wait_for_keyframe_ = true;
      RTC_LOG(LS_INFO) << CodecName(codec_type_)
                       << " waiting for key frame (reason=" << wait_reason_
                       << ")";
    }
    MaybeLogSummary(ntp_time_ms);
    return WEBRTC_VIDEO_CODEC_OK;
  }
  logged_wait_for_keyframe_ = false;

  // The OBS encoder owns the bitrate and the frame rate. Do not consult the
  // bandwidth estimate here: one dropped frame breaks the rest of the GOP
  // (OBS ignores PLI/FIR), so a rate-control gate turns into visible block
  // noise until the next key frame. The pacer and the network decide what can
  // actually be sent.
  const std::vector<uint8_t>& data = encoded.data();

  webrtc::EncodedImage image;
  image.SetEncodedData(
      webrtc::EncodedImageBuffer::Create(data.data(), data.size()));
  image._encodedWidth = static_cast<uint32_t>(encoded.width());
  image._encodedHeight = static_cast<uint32_t>(encoded.height());
  image.SetFrameType(is_key_frame ? webrtc::VideoFrameType::kVideoFrameKey
                                  : webrtc::VideoFrameType::kVideoFrameDelta);
  image.SetRtpTimestamp(frame.rtp_timestamp());
  image.capture_time_ms_ = frame.timestamp_us() / 1000;
  image.ntp_time_ms_ = frame.ntp_time_ms();
  image.rotation_ = frame.rotation();
  image.SetSimulcastIndex(0);
  image.set_end_of_temporal_unit(true);

  webrtc::CodecSpecificInfo codec_info;
  codec_info.codecType = webrtc::kVideoCodecH264;
  codec_info.codecSpecific.H264.packetization_mode =
      webrtc::H264PacketizationMode::NonInterleaved;
  codec_info.codecSpecific.H264.temporal_idx = 0;
  codec_info.codecSpecific.H264.base_layer_sync = false;
  codec_info.codecSpecific.H264.idr_frame = is_key_frame;
  codec_info.end_of_picture = true;

  const webrtc::EncodedImageCallback::Result result =
      callback_->OnEncodedImage(image, &codec_info);
  if (result.error != webrtc::EncodedImageCallback::Result::OK) {
    ++stats_send_err_;
    RTC_LOG(LS_WARNING) << CodecName(codec_type_)
                        << " OnEncodedImage failed (error="
                        << static_cast<int>(result.error)
                        << " is_key_frame=" << (is_key_frame ? 1 : 0)
                        << " size=" << data.size() << " rtp_ts=" << rtp_ts
                        << " seq=" << seq << ")";
    // The frame was not sent. Hold deltas until a key frame can restart the
    // stream without broken references, and ask the sender for one once.
    if (!wait_for_keyframe_) {
      wait_for_keyframe_ = true;
      wait_reason_ = "send_error";
      logged_wait_for_keyframe_ = true;
      RTC_LOG(LS_INFO) << CodecName(codec_type_)
                       << " waiting for key frame (reason=send_error err="
                       << static_cast<int>(result.error) << ")";
    }
    if (!key_frame_request_sent_) {
      key_frame_request_sent_ = true;
      ++stats_kf_req_;
      encoded.RequestKeyFrame();
    }
    MaybeLogSummary(ntp_time_ms);
    return WEBRTC_VIDEO_CODEC_ERROR;
  }
  ++stats_encoded_;
  if (is_key_frame) {
    ++stats_key_;
  }
  MaybeLogSummary(ntp_time_ms);
  return WEBRTC_VIDEO_CODEC_OK;
}

void PassthroughVideoEncoder::MaybeLogSummary(int64_t ntp_time_ms) {
  if (last_summary_ntp_ms_ < 0 && ntp_time_ms > 0) {
    last_summary_ntp_ms_ = ntp_time_ms;
  }
  const bool frame_trigger =
      (stats_in_ - last_summary_in_) >= kSummaryIntervalFrames;
  const bool time_trigger =
      ntp_time_ms > 0 && last_summary_ntp_ms_ > 0 &&
      (ntp_time_ms - last_summary_ntp_ms_) >= kSummaryIntervalNtpMs;
  if (!frame_trigger && !time_trigger) {
    return;
  }
  last_summary_in_ = stats_in_;
  if (ntp_time_ms > 0) {
    last_summary_ntp_ms_ = ntp_time_ms;
  }
  RTC_LOG(LS_INFO) << CodecName(codec_type_) << " summary: in=" << stats_in_
                   << " encoded=" << stats_encoded_ << " key=" << stats_key_
                   << " drop_wait=" << stats_drop_wait_
                   << " send_err=" << stats_send_err_
                   << " seq_gaps=" << stats_seq_gaps_
                   << " ntp_gaps=" << stats_ntp_gaps_
                   << " kf_req=" << stats_kf_req_
                   << " max_rtp_delta=" << max_rtp_delta_ticks_;
  max_rtp_delta_ticks_ = 0;
}

void PassthroughVideoEncoder::SetRates(
    const RateControlParameters& parameters) {
  rates_ = parameters;
  if (fallback_initialized_ && fallback_) {
    fallback_->SetRates(parameters);
  }
}

webrtc::VideoEncoder::EncoderInfo PassthroughVideoEncoder::GetEncoderInfo()
    const {
  // Before the first frame the mode is unknown; report the passthrough
  // capability contract so an encoded relay stream does not get mismatched
  // pipeline settings, and never query an uninitialized fallback. Once the
  // stream is decided as fallback (including simulcast chosen in InitEncode),
  // delegate to the initialized fallback's own capabilities.
  if (decided_ && !passthrough_ && fallback_initialized_ && fallback_) {
    return fallback_->GetEncoderInfo();
  }
  // This capability set is part of the encoded-frame contract: scaling is
  // disabled and alignment is 1 so WebRTC does not ask the source or adapter
  // to crop/scale an encoded kNative frame (which has no I420 representation),
  // and supports_native_handle tells the pipeline the encoder consumes the
  // encoded buffer directly. EncodePassthrough forwards it without conversion.
  EncoderInfo info;
  info.implementation_name = CodecName(codec_type_);
  info.scaling_settings = VideoEncoder::ScalingSettings::kOff;
  info.requested_resolution_alignment = 1;
  info.supports_native_handle = true;
  info.has_trusted_rate_controller = true;
  info.is_hardware_accelerated = true;
  info.supports_simulcast = false;
  return info;
}

bool PassthroughVideoEncoder::InitFallback() {
  if (fallback_initialized_) {
    return true;
  }
  if (!fallback_ || !encoder_settings_) {
    RTC_LOG(LS_ERROR) << "PassthroughH264 has no fallback encoder";
    return false;
  }
  if (fallback_->InitEncode(&codec_settings_, *encoder_settings_) !=
      WEBRTC_VIDEO_CODEC_OK) {
    RTC_LOG(LS_ERROR) << "PassthroughH264 fallback InitEncode failed";
    return false;
  }
  fallback_->RegisterEncodeCompleteCallback(callback_);
  if (rates_) {
    fallback_->SetRates(*rates_);
  }
  fallback_initialized_ = true;
  return true;
}

PassthroughVideoEncoderFactory::PassthroughVideoEncoderFactory(
    std::unique_ptr<webrtc::VideoEncoderFactory> delegate)
    : delegate_(std::move(delegate)) {}

PassthroughVideoEncoderFactory::~PassthroughVideoEncoderFactory() = default;

std::vector<webrtc::SdpVideoFormat>
PassthroughVideoEncoderFactory::GetSupportedFormats() const {
  if (!IsEncodedRelayPassthroughEnabled()) {
    return delegate_->GetSupportedFormats();
  }
  return AppendPassthroughFormats(delegate_->GetSupportedFormats());
}

std::vector<webrtc::SdpVideoFormat>
PassthroughVideoEncoderFactory::GetImplementations() const {
  if (!IsEncodedRelayPassthroughEnabled()) {
    return delegate_->GetImplementations();
  }
  return AppendPassthroughFormats(delegate_->GetImplementations());
}

webrtc::VideoEncoderFactory::CodecSupport
PassthroughVideoEncoderFactory::QueryCodecSupport(
    const webrtc::SdpVideoFormat& format,
    std::optional<std::string> scalability_mode,
    std::optional<webrtc::Resolution> resolution) const {
  const CodecSupport delegate_support =
      delegate_->QueryCodecSupport(format, scalability_mode, resolution);
  if (!IsEncodedRelayPassthroughEnabled()) {
    return delegate_support;
  }
  // The encoder itself only forwards one spatial and one temporal layer, so
  // anything but L1T1 stays unsupported here. `FallbackToDefaultScalability-
  // ModeIfNotSupported()` in media/engine/webrtc_video_engine.cc consults this
  // method and rewrites an unsupported mode to L1T1, so a publisher that keeps
  // its L1T3 encoding still reaches `InitEncode()` with L1T1.
  const bool passthrough_scalable =
      !scalability_mode.has_value() || *scalability_mode == "L1T1";
  if (IsH264(format)) {
    // H.264 always goes through the passthrough encoder, so the delegate
    // supporting the codec must not bypass the L1T1 restriction.
    CodecSupport support;
    support.is_supported = passthrough_scalable;
    support.is_power_efficient =
        passthrough_scalable && delegate_support.is_power_efficient;
    return support;
  }
  return delegate_support;
}

std::unique_ptr<webrtc::VideoEncoder> PassthroughVideoEncoderFactory::Create(
    const webrtc::Environment& env,
    const webrtc::SdpVideoFormat& format) {
  if (!IsEncodedRelayPassthroughEnabled()) {
    return delegate_->Create(env, format);
  }
  if (IsH264(format)) {
    return std::make_unique<PassthroughVideoEncoder>(
        delegate_->Create(env, format), webrtc::kVideoCodecH264);
  }
  return delegate_->Create(env, format);
}

}  // namespace libwebrtc
