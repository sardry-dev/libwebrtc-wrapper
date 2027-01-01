#include "src/passthrough_audio_encoder.h"

#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <span>
#include <utility>
#include <vector>

#include "api/environment/environment.h"
#include "api/environment/environment_factory.h"
#include "api/make_ref_counted.h"
#include "rtc_base/buffer.h"
#include "rtc_encoded_relay_control.h"
#include "rtc_passthrough_audio.h"
#include "test/gtest.h"

namespace {

using libwebrtc::passthrough_audio::CarrierHeader;
using libwebrtc::passthrough_audio::CarrierTotalFor;
using libwebrtc::passthrough_audio::IsCarrier;
using libwebrtc::passthrough_audio::kCarrierBytesPer10Ms;
using libwebrtc::passthrough_audio::kCarrierSamplesPer10Ms;
using libwebrtc::passthrough_audio::kHeaderSize;
using libwebrtc::passthrough_audio::kMaxPayloadSize;
using libwebrtc::passthrough_audio::ParseCarrier;
using libwebrtc::passthrough_audio::WriteCarrier;

class FakeFallbackAudioEncoder : public webrtc::AudioEncoder {
 public:
  explicit FakeFallbackAudioEncoder(size_t num_channels)
      : num_channels_(num_channels) {}

  int SampleRateHz() const override { return 48000; }
  size_t NumChannels() const override { return num_channels_; }
  int RtpTimestampRateHz() const override { return 48000; }
  size_t Num10MsFramesInNextPacket() const override { return 1; }
  size_t Max10MsFramesInAPacket() const override { return 6; }
  int GetTargetBitrate() const override { return 64000; }
  std::optional<std::pair<webrtc::TimeDelta, webrtc::TimeDelta>>
  GetFrameLengthRange() const override {
    return std::nullopt;
  }
  std::optional<std::pair<webrtc::DataRate, webrtc::DataRate>>
  GetBitrateRange() const override {
    return std::nullopt;
  }
  void Reset() override { ++reset_calls; }
  bool SetFec(bool) override { return true; }
  bool SetDtx(bool) override { return true; }
  bool GetDtx() const override { return false; }
  bool SetApplication(Application) override { return true; }
  void SetMaxPlaybackRate(int) override {}
  bool EnableAudioNetworkAdaptor(absl::string_view) override { return true; }
  void DisableAudioNetworkAdaptor() override {}
  void OnReceivedUplinkPacketLossFraction(float) override {}
  void OnReceivedUplinkBandwidth(int, std::optional<int64_t>) override {}
  void OnReceivedRtt(int) override {}
  void OnReceivedOverhead(size_t) override {}
  void SetReceiverFrameLengthRange(int, int) override {}
  webrtc::ANAStats GetANAStats() const override { return {}; }

  int encode_calls = 0;
  int reset_calls = 0;
  size_t last_audio_size = 0;

 protected:
  EncodedInfo EncodeImpl(uint32_t rtp_timestamp,
                         std::span<const int16_t> audio,
                         webrtc::Buffer* encoded) override {
    ++encode_calls;
    last_audio_size = audio.size();
    static constexpr uint8_t kFallback[] = {0xFA, 0x11};
    encoded->AppendData(kFallback, sizeof(kFallback));
    EncodedInfo info;
    info.encoded_bytes = sizeof(kFallback);
    info.encoded_timestamp = rtp_timestamp;
    info.payload_type = 111;
    info.encoder_type = CodecType::kOpus;
    return info;
  }

 private:
  const size_t num_channels_;
};

class FakeAudioEncoderFactory : public webrtc::AudioEncoderFactory {
 public:
  std::vector<webrtc::AudioCodecSpec> GetSupportedEncoders() override {
    return {};
  }
  std::optional<webrtc::AudioCodecInfo> QueryAudioEncoder(
      const webrtc::SdpAudioFormat&) override {
    return std::nullopt;
  }
  std::unique_ptr<webrtc::AudioEncoder> Create(
      const webrtc::Environment& /*env*/,
      const webrtc::SdpAudioFormat& format,
      Options /*options*/) override {
    return std::make_unique<FakeFallbackAudioEncoder>(
        format.num_channels == 0 ? 1 : format.num_channels);
  }
};

webrtc::SdpAudioFormat OpusFormat(const char* name = "opus",
                                  int clockrate_hz = 48000,
                                  size_t num_channels = 1) {
  return webrtc::SdpAudioFormat(name, clockrate_hz, num_channels);
}

std::vector<int16_t> MonoCarrier(uint8_t sequence,
                                 uint8_t index,
                                 uint8_t total,
                                 const uint8_t* payload,
                                 size_t length) {
  std::vector<int16_t> pcm(kCarrierSamplesPer10Ms, 0);
  WriteCarrier(reinterpret_cast<uint8_t*>(pcm.data()), kCarrierBytesPer10Ms,
               sequence, index, total, payload, length);
  return pcm;
}

std::vector<int16_t> StereoCarrier(uint8_t sequence,
                                   uint8_t index,
                                   uint8_t total,
                                   const uint8_t* payload,
                                   size_t length,
                                   int16_t right_channel = 0x1234) {
  const std::vector<int16_t> mono =
      MonoCarrier(sequence, index, total, payload, length);
  std::vector<int16_t> stereo(kCarrierSamplesPer10Ms * 2, right_channel);
  for (size_t i = 0; i < mono.size(); ++i) {
    stereo[i * 2] = mono[i];
  }
  return stereo;
}

std::vector<uint8_t> Payload(size_t size, uint8_t seed = 3) {
  std::vector<uint8_t> payload(size);
  for (size_t i = 0; i < size; ++i) {
    payload[i] = static_cast<uint8_t>(i * 7 + seed);
  }
  return payload;
}

std::unique_ptr<libwebrtc::PassthroughAudioEncoder> MakeEncoder(
    FakeFallbackAudioEncoder** fallback,
    size_t channels = 1) {
  auto owned = std::make_unique<FakeFallbackAudioEncoder>(channels);
  *fallback = owned.get();
  return std::make_unique<libwebrtc::PassthroughAudioEncoder>(
      std::move(owned), /*payload_type=*/111);
}

TEST(PassthroughAudioEncoderTest, MultiCarrierAndNum10MsFrames) {
  FakeFallbackAudioEncoder* fallback = nullptr;
  auto encoder = MakeEncoder(&fallback, 1);
  const std::vector<uint8_t> payload = Payload(kMaxPayloadSize + 10);
  ASSERT_EQ(CarrierTotalFor(payload.size()), 2);
  EXPECT_EQ(encoder->Num10MsFramesInNextPacket(), 1u);

  const std::vector<int16_t> first =
      MonoCarrier(/*sequence=*/7, /*index=*/0, /*total=*/2, payload.data(),
                  kMaxPayloadSize);
  webrtc::Buffer encoded;
  const auto first_info = encoder->Encode(
      /*rtp_timestamp=*/1234,
      std::span<const int16_t>(first), &encoded);
  EXPECT_EQ(first_info.encoded_bytes, 0u);
  EXPECT_EQ(encoded.size(), 0u);
  EXPECT_EQ(fallback->encode_calls, 0);
  EXPECT_EQ(encoder->Num10MsFramesInNextPacket(), 1u);

  const size_t second_length = payload.size() - kMaxPayloadSize;
  const std::vector<int16_t> second =
      MonoCarrier(/*sequence=*/7, /*index=*/1, /*total=*/2,
                  payload.data() + kMaxPayloadSize, second_length);
  const auto second_info = encoder->Encode(
      /*rtp_timestamp=*/1240,
      std::span<const int16_t>(second), &encoded);
  EXPECT_EQ(second_info.encoded_bytes, payload.size());
  EXPECT_EQ(second_info.encoded_timestamp, 1234u);
  EXPECT_EQ(second_info.payload_type, 111);
  EXPECT_EQ(second_info.encoder_type, webrtc::AudioEncoder::CodecType::kOpus);
  ASSERT_EQ(encoded.size(), payload.size());
  EXPECT_EQ(std::memcmp(encoded.data(), payload.data(), payload.size()), 0);
  EXPECT_EQ(fallback->encode_calls, 0);
  EXPECT_EQ(encoder->Num10MsFramesInNextPacket(), 1u);
}

TEST(PassthroughAudioEncoderTest, CorruptCarrierIsDroppedAndResetsPending) {
  FakeFallbackAudioEncoder* fallback = nullptr;
  auto encoder = MakeEncoder(&fallback, 1);
  const std::vector<uint8_t> payload = Payload(100);

  std::vector<int16_t> corrupt =
      MonoCarrier(/*sequence=*/1, /*index=*/0, /*total=*/1, payload.data(),
                  payload.size());
  reinterpret_cast<uint8_t*>(corrupt.data())[kHeaderSize] ^= 0xFF;
  EXPECT_TRUE(IsCarrier(reinterpret_cast<const uint8_t*>(corrupt.data()),
                        kCarrierBytesPer10Ms));
  CarrierHeader header;
  EXPECT_FALSE(ParseCarrier(reinterpret_cast<const uint8_t*>(corrupt.data()),
                            kCarrierBytesPer10Ms, &header));

  webrtc::Buffer encoded;
  const auto info = encoder->Encode(
      /*rtp_timestamp=*/10, std::span<const int16_t>(corrupt), &encoded);
  EXPECT_EQ(info.encoded_bytes, 0u);
  EXPECT_EQ(encoded.size(), 0u);
  EXPECT_EQ(fallback->encode_calls, 0);

  const std::vector<int16_t> good =
      MonoCarrier(/*sequence=*/2, /*index=*/0, /*total=*/1, payload.data(),
                  payload.size());
  const auto good_info = encoder->Encode(
      /*rtp_timestamp=*/20, std::span<const int16_t>(good), &encoded);
  EXPECT_EQ(good_info.encoded_bytes, payload.size());
  ASSERT_EQ(encoded.size(), payload.size());
  EXPECT_EQ(std::memcmp(encoded.data(), payload.data(), payload.size()), 0);
}

TEST(PassthroughAudioEncoderTest, StereoCarrierReadsFirstChannelOnly) {
  FakeFallbackAudioEncoder* fallback = nullptr;
  auto encoder = MakeEncoder(&fallback, 2);
  const std::vector<uint8_t> payload = Payload(120, 9);
  const std::vector<int16_t> stereo =
      StereoCarrier(/*sequence=*/3, /*index=*/0, /*total=*/1, payload.data(),
                    payload.size());

  webrtc::Buffer encoded;
  const auto info = encoder->Encode(
      /*rtp_timestamp=*/30, std::span<const int16_t>(stereo), &encoded);
  EXPECT_EQ(info.encoded_bytes, payload.size());
  ASSERT_EQ(encoded.size(), payload.size());
  EXPECT_EQ(std::memcmp(encoded.data(), payload.data(), payload.size()), 0);
  EXPECT_EQ(fallback->encode_calls, 0);

  // A carrier in channel 1 only is ordinary audio for channel 0 and must go
  // to the wrapped encoder instead of being parsed as a carrier.
  std::vector<int16_t> right_only(kCarrierSamplesPer10Ms * 2, 0);
  const std::vector<int16_t> mono =
      MonoCarrier(/*sequence=*/4, /*index=*/0, /*total=*/1, payload.data(),
                  payload.size());
  for (size_t i = 0; i < mono.size(); ++i) {
    right_only[i * 2 + 1] = mono[i];
  }
  webrtc::Buffer fallback_encoded;
  const auto fallback_info = encoder->Encode(
      /*rtp_timestamp=*/40, std::span<const int16_t>(right_only),
      &fallback_encoded);
  EXPECT_EQ(fallback->encode_calls, 1);
  EXPECT_EQ(fallback->last_audio_size, right_only.size());
  EXPECT_EQ(fallback_info.encoded_bytes, 2u);
  EXPECT_EQ(fallback_encoded.size(), 2u);
}

TEST(PassthroughAudioEncoderTest, OrdinaryAudioUsesFallback) {
  FakeFallbackAudioEncoder* fallback = nullptr;
  auto encoder = MakeEncoder(&fallback, 1);
  std::vector<int16_t> pcm(kCarrierSamplesPer10Ms, 123);
  webrtc::Buffer encoded;
  const auto info = encoder->Encode(
      /*rtp_timestamp=*/50, std::span<const int16_t>(pcm), &encoded);
  EXPECT_EQ(fallback->encode_calls, 1);
  EXPECT_EQ(fallback->last_audio_size, pcm.size());
  EXPECT_EQ(info.encoded_bytes, 2u);
  EXPECT_EQ(encoded.size(), 2u);
}

TEST(PassthroughAudioEncoderTest, ResetClearsPendingCarrier) {
  FakeFallbackAudioEncoder* fallback = nullptr;
  auto encoder = MakeEncoder(&fallback, 1);
  const std::vector<uint8_t> payload = Payload(kMaxPayloadSize + 5);
  const std::vector<int16_t> first =
      MonoCarrier(/*sequence=*/5, /*index=*/0, /*total=*/2, payload.data(),
                  kMaxPayloadSize);
  webrtc::Buffer encoded;
  encoder->Encode(/*rtp_timestamp=*/60,
                  std::span<const int16_t>(first), &encoded);
  encoder->Reset();
  EXPECT_EQ(fallback->reset_calls, 1);
  EXPECT_EQ(encoder->Num10MsFramesInNextPacket(), 1u);

  const size_t second_length = payload.size() - kMaxPayloadSize;
  const std::vector<int16_t> second =
      MonoCarrier(/*sequence=*/5, /*index=*/1, /*total=*/2,
                  payload.data() + kMaxPayloadSize, second_length);
  webrtc::Buffer after_reset;
  const auto dropped = encoder->Encode(
      /*rtp_timestamp=*/70, std::span<const int16_t>(second), &after_reset);
  EXPECT_EQ(dropped.encoded_bytes, 0u);
  EXPECT_EQ(after_reset.size(), 0u);
  EXPECT_EQ(fallback->encode_calls, 0);

  const auto restarted_first = encoder->Encode(
      /*rtp_timestamp=*/80, std::span<const int16_t>(first), &after_reset);
  EXPECT_EQ(restarted_first.encoded_bytes, 0u);
  const auto restarted_second = encoder->Encode(
      /*rtp_timestamp=*/90, std::span<const int16_t>(second), &after_reset);
  EXPECT_EQ(restarted_second.encoded_bytes, payload.size());
  EXPECT_EQ(after_reset.size(), payload.size());
}

class ScopedEncodedRelayPassthrough {
 public:
  explicit ScopedEncodedRelayPassthrough(bool enabled)
      : previous_(libwebrtc::IsEncodedRelayPassthroughEnabled()) {
    libwebrtc::SetEncodedRelayPassthroughEnabled(enabled);
  }
  ~ScopedEncodedRelayPassthrough() {
    libwebrtc::SetEncodedRelayPassthroughEnabled(previous_);
  }

 private:
  const bool previous_;
};

TEST(EncodedRelayControlTest, DefaultsToDisabledAndToggles) {
  EXPECT_FALSE(libwebrtc::IsEncodedRelayPassthroughEnabled());
  {
    ScopedEncodedRelayPassthrough flag(/*enabled=*/true);
    EXPECT_TRUE(libwebrtc::IsEncodedRelayPassthroughEnabled());
  }
  EXPECT_FALSE(libwebrtc::IsEncodedRelayPassthroughEnabled());
}

TEST(PassthroughAudioEncoderFactoryTest, WrapsOnlyPlain48kMonoStereoOpus) {
  ScopedEncodedRelayPassthrough flag(/*enabled=*/true);
  webrtc::EnvironmentFactory environment_factory;
  const webrtc::Environment env = environment_factory.Create();
  auto factory = webrtc::make_ref_counted<FakeAudioEncoderFactory>();
  libwebrtc::PassthroughAudioEncoderFactory wrapper(factory);
  const libwebrtc::PassthroughAudioEncoderFactory::Options options{};

  auto opus_mono = wrapper.Create(env, OpusFormat("opus", 48000, 1), options);
  EXPECT_NE(dynamic_cast<libwebrtc::PassthroughAudioEncoder*>(
                opus_mono.get()),
            nullptr);
  auto opus_stereo = wrapper.Create(env, OpusFormat("opus", 48000, 2),
                                    options);
  EXPECT_NE(dynamic_cast<libwebrtc::PassthroughAudioEncoder*>(
                opus_stereo.get()),
            nullptr);
  auto opus_16k = wrapper.Create(env, OpusFormat("opus", 16000, 1), options);
  EXPECT_EQ(dynamic_cast<libwebrtc::PassthroughAudioEncoder*>(
                opus_16k.get()),
            nullptr);
  auto multiopus = wrapper.Create(env, OpusFormat("multiopus", 48000, 1),
                                  options);
  EXPECT_EQ(dynamic_cast<libwebrtc::PassthroughAudioEncoder*>(
                multiopus.get()),
            nullptr);
}

TEST(PassthroughAudioEncoderFactoryTest, DisabledDelegatesUnchanged) {
  ScopedEncodedRelayPassthrough flag(/*enabled=*/false);
  webrtc::EnvironmentFactory environment_factory;
  const webrtc::Environment env = environment_factory.Create();
  auto factory = webrtc::make_ref_counted<FakeAudioEncoderFactory>();
  libwebrtc::PassthroughAudioEncoderFactory wrapper(factory);
  const libwebrtc::PassthroughAudioEncoderFactory::Options options{};

  auto opus_mono = wrapper.Create(env, OpusFormat("opus", 48000, 1), options);
  EXPECT_EQ(dynamic_cast<libwebrtc::PassthroughAudioEncoder*>(
                opus_mono.get()),
            nullptr);
  EXPECT_NE(dynamic_cast<FakeFallbackAudioEncoder*>(opus_mono.get()), nullptr);
}

}  // namespace
