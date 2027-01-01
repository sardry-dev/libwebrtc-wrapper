#ifndef LIB_WEBRTC_PASSTHROUGH_VIDEO_ENCODER_HXX
#define LIB_WEBRTC_PASSTHROUGH_VIDEO_ENCODER_HXX

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "api/environment/environment.h"
#include "api/video/video_codec_type.h"
#include "api/video_codecs/video_encoder.h"
#include "api/video_codecs/video_encoder_factory.h"

namespace libwebrtc {

class EncodedVideoFrameBuffer;

// A VideoEncoder that forwards RTCVideoFrame::CreateEncoded() H.264 frames as
// an EncodedImage without touching the H.264 bitstream. The first frame decides
// the mode: encoded frames relay, anything else switches to the wrapped
// encoder.
class PassthroughVideoEncoder : public webrtc::VideoEncoder {
 public:
  PassthroughVideoEncoder(std::unique_ptr<webrtc::VideoEncoder> fallback,
                          webrtc::VideoCodecType codec_type);
  ~PassthroughVideoEncoder() override;

  int InitEncode(const webrtc::VideoCodec* codec_settings,
                 const webrtc::VideoEncoder::Settings& settings) override;
  int32_t RegisterEncodeCompleteCallback(
      webrtc::EncodedImageCallback* callback) override;
  int32_t Release() override;
  int32_t Encode(
      const webrtc::VideoFrame& frame,
      const std::vector<webrtc::VideoFrameType>* frame_types) override;
  void SetRates(const RateControlParameters& parameters) override;
  EncoderInfo GetEncoderInfo() const override;

 private:
  int32_t EncodePassthrough(const webrtc::VideoFrame& frame,
                            const class EncodedVideoFrameBuffer& encoded);
  void MaybeLogSummary(int64_t ntp_time_ms);
  bool InitFallback();

  std::unique_ptr<webrtc::VideoEncoder> fallback_;
  const webrtc::VideoCodecType codec_type_;
  webrtc::EncodedImageCallback* callback_ = nullptr;
  webrtc::VideoCodec codec_settings_;
  std::optional<webrtc::VideoEncoder::Settings> encoder_settings_;
  std::optional<RateControlParameters> rates_;

  bool decided_ = false;
  bool passthrough_ = false;
  bool fallback_initialized_ = false;

  // Set when a frame was demonstrably lost before the encoder (a gap in the
  // upstream source_sequence assigned by RTCVideoSourceImpl, a >500 ms jump in
  // the input NTP timeline, or a failed OnEncodedImage). Delta frames are
  // dropped until the sender produces a key frame, so the receiver never sees
  // a broken reference chain. A `frame_types` KEY request is not a trigger:
  // it only says a viewer asked for one, which is not evidence of a hole in
  // this pipeline.
  bool wait_for_keyframe_ = true;
  bool key_frame_request_sent_ = false;
  int64_t last_frame_ntp_ms_ = -1;
  uint64_t last_source_sequence_ = 0;
  bool logged_wait_for_keyframe_ = false;
  const char* wait_reason_ = "init";
  uint64_t dropped_while_waiting_ = 0;

  // Diagnostic counters for periodic summary logging.
  bool has_last_rtp_ts_ = false;
  uint32_t last_rtp_ts_ = 0;
  uint32_t max_rtp_delta_ticks_ = 0;
  uint64_t stats_in_ = 0;
  uint64_t stats_encoded_ = 0;
  uint64_t stats_key_ = 0;
  uint64_t stats_drop_wait_ = 0;
  uint64_t stats_send_err_ = 0;
  uint64_t stats_seq_gaps_ = 0;
  uint64_t stats_ntp_gaps_ = 0;
  uint64_t stats_kf_req_ = 0;
  uint64_t last_summary_in_ = 0;
  int64_t last_summary_ntp_ms_ = -1;

  int requested_key_frames_ = 0;
};

// Wraps another encoder factory: adds the H.264 formats the passthrough
// encoder accepts when the delegate does not advertise them, and returns a
// PassthroughVideoEncoder for H.264. AV1 is never advertised or wrapped.
class PassthroughVideoEncoderFactory : public webrtc::VideoEncoderFactory {
 public:
  explicit PassthroughVideoEncoderFactory(
      std::unique_ptr<webrtc::VideoEncoderFactory> delegate);
  ~PassthroughVideoEncoderFactory() override;

  std::vector<webrtc::SdpVideoFormat> GetSupportedFormats() const override;
  std::vector<webrtc::SdpVideoFormat> GetImplementations() const override;
  CodecSupport QueryCodecSupport(
      const webrtc::SdpVideoFormat& format,
      std::optional<std::string> scalability_mode,
      std::optional<webrtc::Resolution> resolution) const override;
  std::unique_ptr<webrtc::VideoEncoder> Create(
      const webrtc::Environment& env,
      const webrtc::SdpVideoFormat& format) override;

 private:
  std::unique_ptr<webrtc::VideoEncoderFactory> delegate_;
};

}  // namespace libwebrtc

#endif  // LIB_WEBRTC_PASSTHROUGH_VIDEO_ENCODER_HXX
