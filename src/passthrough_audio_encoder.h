#ifndef LIB_WEBRTC_PASSTHROUGH_AUDIO_ENCODER_HXX
#define LIB_WEBRTC_PASSTHROUGH_AUDIO_ENCODER_HXX

#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "api/audio_codecs/audio_encoder.h"
#include "api/audio_codecs/audio_encoder_factory.h"
#include "api/environment/environment.h"
#include "rtc_passthrough_audio.h"

namespace libwebrtc {

// An AudioEncoder that forwards Opus packets carried inside the PCM it is fed
// (written with libwebrtc::passthrough_audio::WriteCarrier). Input that is not
// a carrier (a microphone, or a muted track) goes to the wrapped encoder, so a
// stream that never relays audio behaves like the built-in Opus encoder.
class PassthroughAudioEncoder : public webrtc::AudioEncoder {
 public:
  PassthroughAudioEncoder(std::unique_ptr<webrtc::AudioEncoder> fallback,
                          int payload_type);
  ~PassthroughAudioEncoder() override;

  int SampleRateHz() const override;
  size_t NumChannels() const override;
  int RtpTimestampRateHz() const override;
  size_t Num10MsFramesInNextPacket() const override;
  size_t Max10MsFramesInAPacket() const override;
  int GetTargetBitrate() const override;
  std::optional<std::pair<webrtc::TimeDelta, webrtc::TimeDelta>>
  GetFrameLengthRange() const override;
  std::optional<std::pair<webrtc::DataRate, webrtc::DataRate>> GetBitrateRange()
      const override;

  void Reset() override;
  bool SetFec(bool enable) override;
  bool SetDtx(bool enable) override;
  bool GetDtx() const override;
  bool SetApplication(Application application) override;
  void SetMaxPlaybackRate(int frequency_hz) override;
  bool EnableAudioNetworkAdaptor(absl::string_view config) override;
  void DisableAudioNetworkAdaptor() override;
  void OnReceivedUplinkPacketLossFraction(
      float uplink_packet_loss_fraction) override;
  void OnReceivedUplinkBandwidth(
      int target_audio_bitrate_bps,
      std::optional<int64_t> bwe_period_ms) override;
  void OnReceivedRtt(int rtt_ms) override;
  void OnReceivedOverhead(size_t overhead_bytes_per_packet) override;
  void SetReceiverFrameLengthRange(int min_frame_length_ms,
                                   int max_frame_length_ms) override;
  webrtc::ANAStats GetANAStats() const override;

 protected:
  EncodedInfo EncodeImpl(uint32_t rtp_timestamp,
                         std::span<const int16_t> audio,
                         webrtc::Buffer* encoded) override;

 private:
  EncodedInfo EncodeCarrier(uint32_t rtp_timestamp,
                            const uint8_t* bytes,
                            size_t carrier_bytes,
                            const passthrough_audio::CarrierHeader& header,
                            webrtc::Buffer* encoded);
  void ResetPending();

  std::unique_ptr<webrtc::AudioEncoder> fallback_;
  const int payload_type_;

  // Reassembly state for the packet currently being carried. Only one packet
  // is in flight at a time; carriers of a newer packet replace the state.
  bool pending_ = false;
  uint8_t pending_sequence_ = 0;
  uint8_t pending_total_ = 0;
  uint8_t pending_received_ = 0;
  uint32_t pending_timestamp_ = 0;
  std::vector<uint8_t> pending_data_;
};

// Wraps another audio encoder factory and returns a PassthroughAudioEncoder for
// Opus. Other formats are created by the wrapped factory untouched.
class PassthroughAudioEncoderFactory : public webrtc::AudioEncoderFactory {
 public:
  explicit PassthroughAudioEncoderFactory(
      webrtc::scoped_refptr<webrtc::AudioEncoderFactory> delegate);

  std::vector<webrtc::AudioCodecSpec> GetSupportedEncoders() override;
  std::optional<webrtc::AudioCodecInfo> QueryAudioEncoder(
      const webrtc::SdpAudioFormat& format) override;
  std::unique_ptr<webrtc::AudioEncoder> Create(
      const webrtc::Environment& env,
      const webrtc::SdpAudioFormat& format,
      Options options) override;

 private:
  webrtc::scoped_refptr<webrtc::AudioEncoderFactory> delegate_;
};

}  // namespace libwebrtc

#endif  // LIB_WEBRTC_PASSTHROUGH_AUDIO_ENCODER_HXX
