#include "passthrough_audio_encoder.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstring>
#include <string>
#include <utility>

#include "api/audio_codecs/audio_encoder_factory.h"
#include "rtc_base/logging.h"
#include "rtc_encoded_relay_control.h"
#include "rtc_passthrough_audio.h"

namespace libwebrtc {

namespace {

bool IsOpus(const webrtc::SdpAudioFormat& format) {
  // multiopus uses a different codec name, and other sample rates cannot fit
  // the 10 ms 48 kHz carrier, so only plain 48 kHz mono/stereo Opus is wrapped.
  std::string name = format.name;
  std::transform(name.begin(), name.end(), name.begin(),
                 [](unsigned char c) {
                   return static_cast<char>(std::tolower(c));
                 });
  return name == "opus" && format.clockrate_hz == 48000 &&
         format.num_channels >= 1 && format.num_channels <= 2;
}

}  // namespace

PassthroughAudioEncoder::PassthroughAudioEncoder(
    std::unique_ptr<webrtc::AudioEncoder> fallback,
    int payload_type)
    : fallback_(std::move(fallback)), payload_type_(payload_type) {}

PassthroughAudioEncoder::~PassthroughAudioEncoder() = default;

int PassthroughAudioEncoder::SampleRateHz() const {
  return fallback_->SampleRateHz();
}

size_t PassthroughAudioEncoder::NumChannels() const {
  return fallback_->NumChannels();
}

int PassthroughAudioEncoder::RtpTimestampRateHz() const {
  return fallback_->RtpTimestampRateHz();
}

size_t PassthroughAudioEncoder::Num10MsFramesInNextPacket() const {
  // EncodeImpl consumes exactly one 10 ms carrier per call, even while a
  // multi-carrier Opus packet is being reassembled.
  return 1;
}

size_t PassthroughAudioEncoder::Max10MsFramesInAPacket() const {
  return 6;
}

int PassthroughAudioEncoder::GetTargetBitrate() const {
  return fallback_->GetTargetBitrate();
}

std::optional<std::pair<webrtc::TimeDelta, webrtc::TimeDelta>>
PassthroughAudioEncoder::GetFrameLengthRange() const {
  return fallback_->GetFrameLengthRange();
}

std::optional<std::pair<webrtc::DataRate, webrtc::DataRate>>
PassthroughAudioEncoder::GetBitrateRange() const {
  return fallback_->GetBitrateRange();
}

void PassthroughAudioEncoder::Reset() {
  fallback_->Reset();
  ResetPending();
}

bool PassthroughAudioEncoder::SetFec(bool enable) {
  return fallback_->SetFec(enable);
}

bool PassthroughAudioEncoder::SetDtx(bool enable) {
  return fallback_->SetDtx(enable);
}

bool PassthroughAudioEncoder::GetDtx() const {
  return fallback_->GetDtx();
}

bool PassthroughAudioEncoder::SetApplication(Application application) {
  return fallback_->SetApplication(application);
}

void PassthroughAudioEncoder::SetMaxPlaybackRate(int frequency_hz) {
  fallback_->SetMaxPlaybackRate(frequency_hz);
}

bool PassthroughAudioEncoder::EnableAudioNetworkAdaptor(
    absl::string_view config) {
  return fallback_->EnableAudioNetworkAdaptor(config);
}

void PassthroughAudioEncoder::DisableAudioNetworkAdaptor() {
  fallback_->DisableAudioNetworkAdaptor();
}

void PassthroughAudioEncoder::OnReceivedUplinkPacketLossFraction(
    float uplink_packet_loss_fraction) {
  fallback_->OnReceivedUplinkPacketLossFraction(uplink_packet_loss_fraction);
}

void PassthroughAudioEncoder::OnReceivedUplinkBandwidth(
    int target_audio_bitrate_bps,
    std::optional<int64_t> bwe_period_ms) {
  fallback_->OnReceivedUplinkBandwidth(target_audio_bitrate_bps,
                                       bwe_period_ms);
}

void PassthroughAudioEncoder::OnReceivedRtt(int rtt_ms) {
  fallback_->OnReceivedRtt(rtt_ms);
}

void PassthroughAudioEncoder::OnReceivedOverhead(
    size_t overhead_bytes_per_packet) {
  fallback_->OnReceivedOverhead(overhead_bytes_per_packet);
}

void PassthroughAudioEncoder::SetReceiverFrameLengthRange(
    int min_frame_length_ms,
    int max_frame_length_ms) {
  fallback_->SetReceiverFrameLengthRange(min_frame_length_ms,
                                         max_frame_length_ms);
}

webrtc::ANAStats PassthroughAudioEncoder::GetANAStats() const {
  return fallback_->GetANAStats();
}

webrtc::AudioEncoder::EncodedInfo PassthroughAudioEncoder::EncodeImpl(
    uint32_t rtp_timestamp,
    std::span<const int16_t> audio,
    webrtc::Buffer* encoded) {
  const size_t num_channels = NumChannels();
  const size_t samples_per_channel =
      num_channels > 0 ? audio.size() / num_channels : 0;
  if (num_channels > 0 && audio.size() == samples_per_channel * num_channels &&
      samples_per_channel == passthrough_audio::kCarrierSamplesPer10Ms &&
      SampleRateHz() ==
          static_cast<int>(passthrough_audio::kCarrierSampleRateHz)) {
    // A carrier stores its header in the first channel. Audio arrives
    // interleaved, so copy channel 0 into contiguous bytes before parsing;
    // reinterpreting the whole interleaved buffer would read every other
    // sample on stereo input.
    const size_t carrier_bytes = samples_per_channel * sizeof(int16_t);
    std::array<uint8_t, passthrough_audio::kCarrierBytesPer10Ms>
        first_channel{};
    if (carrier_bytes <= first_channel.size()) {
      if (num_channels == 1) {
        std::memcpy(first_channel.data(), audio.data(), carrier_bytes);
      } else {
        for (size_t i = 0; i < samples_per_channel; ++i) {
          const int16_t sample = audio[i * num_channels];
          std::memcpy(first_channel.data() + i * sizeof(int16_t), &sample,
                      sizeof(sample));
        }
      }
      passthrough_audio::CarrierHeader header;
      if (passthrough_audio::ParseCarrier(first_channel.data(), carrier_bytes,
                                          &header)) {
        return EncodeCarrier(rtp_timestamp, first_channel.data(),
                             carrier_bytes, header, encoded);
      }
      if (passthrough_audio::IsCarrier(first_channel.data(), carrier_bytes)) {
        // A damaged carrier would sound like noise if it went to the Opus
        // encoder, so drop it and start over with the next packet.
        ResetPending();
        return EncodedInfo();
      }
    }
  }

  // Ordinary audio (a microphone, a muted relay track, or a stream that never
  // relays audio) belongs to the wrapped encoder.
  ResetPending();
  return fallback_->Encode(rtp_timestamp, audio, encoded);
}

webrtc::AudioEncoder::EncodedInfo PassthroughAudioEncoder::EncodeCarrier(
    uint32_t rtp_timestamp,
    const uint8_t* bytes,
    size_t carrier_bytes,
    const passthrough_audio::CarrierHeader& header,
    webrtc::Buffer* encoded) {
  RTC_DCHECK_LE(passthrough_audio::kHeaderSize + header.length, carrier_bytes);

  if (header.index == 0) {
    pending_ = true;
    pending_sequence_ = header.sequence;
    pending_total_ = header.total;
    pending_received_ = 0;
    pending_timestamp_ = rtp_timestamp;
    pending_data_.clear();
  } else if (!pending_ || header.sequence != pending_sequence_ ||
             header.total != pending_total_ ||
             header.index != pending_received_ + 1) {
    // Carriers of a packet are unusable when one of them is missing. The
    // receiver reorders audio before the relay, so this only happens on loss.
    ResetPending();
    return EncodedInfo();
  }

  pending_data_.insert(
      pending_data_.end(), bytes + passthrough_audio::kHeaderSize,
      bytes + passthrough_audio::kHeaderSize + header.length);
  ++pending_received_;

  if (pending_received_ < pending_total_) {
    return EncodedInfo();
  }

  EncodedInfo info;
  info.encoded_bytes = pending_data_.size();
  info.encoded_timestamp = pending_timestamp_;
  info.payload_type = payload_type_;
  info.send_even_if_empty = false;
  info.speech = true;
  info.encoder_type = CodecType::kOpus;
  encoded->AppendData(pending_data_.data(), pending_data_.size());
  ResetPending();
  return info;
}

void PassthroughAudioEncoder::ResetPending() {
  pending_ = false;
  pending_sequence_ = 0;
  pending_total_ = 0;
  pending_received_ = 0;
  pending_timestamp_ = 0;
  pending_data_.clear();
}

PassthroughAudioEncoderFactory::PassthroughAudioEncoderFactory(
    webrtc::scoped_refptr<webrtc::AudioEncoderFactory> delegate)
    : delegate_(std::move(delegate)) {}

std::vector<webrtc::AudioCodecSpec>
PassthroughAudioEncoderFactory::GetSupportedEncoders() {
  return delegate_->GetSupportedEncoders();
}

std::optional<webrtc::AudioCodecInfo>
PassthroughAudioEncoderFactory::QueryAudioEncoder(
    const webrtc::SdpAudioFormat& format) {
  return delegate_->QueryAudioEncoder(format);
}

std::unique_ptr<webrtc::AudioEncoder> PassthroughAudioEncoderFactory::Create(
    const webrtc::Environment& env,
    const webrtc::SdpAudioFormat& format,
    Options options) {
  std::unique_ptr<webrtc::AudioEncoder> encoder =
      delegate_->Create(env, format, options);
  if (!IsEncodedRelayPassthroughEnabled() || !encoder || !IsOpus(format)) {
    return encoder;
  }
  return std::make_unique<PassthroughAudioEncoder>(std::move(encoder),
                                                   options.payload_type);
}

}  // namespace libwebrtc
