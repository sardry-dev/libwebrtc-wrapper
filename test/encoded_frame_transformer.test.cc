#include "src/encoded_frame_transformer.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <thread>
#include <utility>

#include "api/frame_transformer_interface.h"
#include "api/make_ref_counted.h"
#include "api/scoped_refptr.h"
#include "api/units/time_delta.h"
#include "api/units/timestamp.h"
#include "api/video/video_frame_metadata.h"
#include "modules/rtp_rtcp/source/rtp_video_header.h"
#include "rtc_rtp_receiver.h"
#include "test/gtest.h"

namespace webrtc {
// Borrows a friend-allowed name to create the frame-interface passkey, as in
// WebRTC's own frame transformer tests.
class MockTransformableFrame {
 public:
  static TransformableFrameInterface::Passkey CreatePasskey() {
    return TransformableFrameInterface::Passkey();
  }
};
}  // namespace webrtc

namespace {

constexpr uint32_t kSsrc = 0x1234;
constexpr uint8_t kPayload[] = {0x00, 0x00, 0x00, 0x01, 0x65, 0xAB};

class FakeVideoFrame : public webrtc::TransformableVideoFrameInterface {
 public:
  explicit FakeVideoFrame(
      webrtc::VideoCodecType codec =
          webrtc::VideoCodecType::kVideoCodecH264,
      bool is_key_frame = true)
      : webrtc::TransformableVideoFrameInterface(
            webrtc::MockTransformableFrame::CreatePasskey()),
        is_key_frame_(is_key_frame) {
    header_.codec = codec;
  }

  std::span<const uint8_t> GetData() const override { return kPayload; }
  void SetData(std::span<const uint8_t> /*data*/) override {}
  uint8_t GetPayloadType() const override { return 96; }
  uint32_t GetSsrc() const override { return kSsrc; }
  uint32_t GetTimestamp() const override { return 4242; }
  void SetRTPTimestamp(uint32_t /*timestamp*/) override {}
  std::string GetMimeType() const override { return "video/H264"; }
  Direction GetDirection() const override { return Direction::kReceiver; }
  std::optional<webrtc::Timestamp> ReceiveTime() const override {
    return std::nullopt;
  }
  std::optional<webrtc::Timestamp> CaptureTime() const override {
    return std::nullopt;
  }
  std::optional<webrtc::TimeDelta> SenderCaptureTimeOffset() const override {
    return std::nullopt;
  }
  bool IsKeyFrame() const override { return is_key_frame_; }
  webrtc::VideoFrameMetadata Metadata() const override { return metadata_; }
  void SetMetadata(const webrtc::VideoFrameMetadata& metadata) override {
    metadata_ = metadata;
  }
  const webrtc::RTPVideoHeader& header() const override { return header_; }

 private:
  bool is_key_frame_;
  webrtc::VideoFrameMetadata metadata_;
  webrtc::RTPVideoHeader header_;
};

class FakeAudioFrame : public webrtc::TransformableAudioFrameInterface {
 public:
  explicit FakeAudioFrame(std::string mime_type = "audio/opus")
      : webrtc::TransformableAudioFrameInterface(
            webrtc::MockTransformableFrame::CreatePasskey()),
        mime_type_(std::move(mime_type)) {}

  std::span<const uint8_t> GetData() const override { return kPayload; }
  void SetData(std::span<const uint8_t> /*data*/) override {}
  uint8_t GetPayloadType() const override { return 111; }
  uint32_t GetSsrc() const override { return kSsrc; }
  uint32_t GetTimestamp() const override { return 999; }
  void SetRTPTimestamp(uint32_t /*timestamp*/) override {}
  std::string GetMimeType() const override { return mime_type_; }
  Direction GetDirection() const override { return Direction::kReceiver; }
  std::optional<webrtc::Timestamp> ReceiveTime() const override {
    return std::nullopt;
  }
  std::optional<webrtc::Timestamp> CaptureTime() const override {
    return std::nullopt;
  }
  std::optional<webrtc::TimeDelta> SenderCaptureTimeOffset() const override {
    return std::nullopt;
  }
  std::span<const uint32_t> GetContributingSources() const override {
    return {};
  }
  const std::optional<uint16_t> SequenceNumber() const override {
    return 7;
  }
  std::optional<uint64_t> AbsoluteCaptureTimestamp() const override {
    return std::nullopt;
  }
  std::optional<uint8_t> AudioLevel() const override { return std::nullopt; }

 private:
  std::string mime_type_;
};

class RecordingSink : public webrtc::TransformedFrameCallback {
 public:
  void OnTransformedFrame(
      std::unique_ptr<webrtc::TransformableFrameInterface> frame) override {
    if (!frame) {
      return;
    }
    if (frame->GetMimeType().rfind("video/", 0) == 0) {
      ++video_frames;
    } else {
      ++audio_frames;
    }
  }

  int video_frames = 0;
  int audio_frames = 0;
};

class RecordingVideoObserver : public libwebrtc::RTCEncodedVideoFrameObserver {
 public:
  explicit RecordingVideoObserver(const RecordingSink* sink = nullptr)
      : sink_(sink) {}

  void OnEncodedVideoFrame(const uint8_t* data,
                           size_t size,
                           libwebrtc::RTCEncodedVideoCodec codec,
                           bool is_key_frame,
                           int width,
                           int height,
                           uint32_t rtp_timestamp) override {
    ++frames;
    last_size = size;
    last_codec = codec;
    last_key_frame = is_key_frame;
    last_timestamp = rtp_timestamp;
    last_matches_payload =
        size == sizeof(kPayload) && std::memcmp(data, kPayload, size) == 0;
    if (sink_) {
      sink_frames_at_call = sink_->video_frames;
    }
  }

  const RecordingSink* sink_ = nullptr;
  int frames = 0;
  size_t last_size = 0;
  libwebrtc::RTCEncodedVideoCodec last_codec =
      libwebrtc::RTCEncodedVideoCodec::kUnknown;
  bool last_key_frame = false;
  uint32_t last_timestamp = 0;
  bool last_matches_payload = false;
  int sink_frames_at_call = -1;
};

class RecordingAudioObserver : public libwebrtc::RTCEncodedAudioFrameObserver {
 public:
  void OnEncodedAudioFrame(const uint8_t* data,
                           size_t size,
                           const char* mime_type,
                           uint32_t rtp_timestamp) override {
    ++frames;
    last_size = size;
    last_mime_type = mime_type;
    last_timestamp = rtp_timestamp;
    last_matches_payload =
        size == sizeof(kPayload) && std::memcmp(data, kPayload, size) == 0;
  }

  int frames = 0;
  size_t last_size = 0;
  std::string last_mime_type;
  uint32_t last_timestamp = 0;
  bool last_matches_payload = false;
};

class BlockingVideoObserver : public libwebrtc::RTCEncodedVideoFrameObserver {
 public:
  BlockingVideoObserver(std::mutex* mutex,
                        std::condition_variable* cv,
                        bool* entered,
                        bool* release)
      : mutex_(mutex), cv_(cv), entered_(entered), release_(release) {}

  void OnEncodedVideoFrame(const uint8_t* /*data*/,
                           size_t /*size*/,
                           libwebrtc::RTCEncodedVideoCodec /*codec*/,
                           bool /*is_key_frame*/,
                           int /*width*/,
                           int /*height*/,
                           uint32_t /*rtp_timestamp*/) override {
    std::unique_lock<std::mutex> lock(*mutex_);
    *entered_ = true;
    cv_->notify_all();
    cv_->wait(lock, [this] { return *release_; });
  }

 private:
  std::mutex* mutex_;
  std::condition_variable* cv_;
  bool* entered_;
  bool* release_;
};

class ReentrantSink : public webrtc::TransformedFrameCallback {
 public:
  explicit ReentrantSink(libwebrtc::EncodedFrameTransformer* transformer)
      : transformer_(transformer) {}

  void OnTransformedFrame(
      std::unique_ptr<webrtc::TransformableFrameInterface> /*frame*/) override {
    ++frames;
    // Runs outside all transformer locks, so detaching here must not deadlock.
    transformer_->SetVideoObserver(nullptr);
  }

  libwebrtc::EncodedFrameTransformer* transformer_;
  int frames = 0;
};

TEST(EncodedFrameTransformerTest, NoObserverForwardsFramesToDecoder) {
  auto transformer =
      webrtc::make_ref_counted<libwebrtc::EncodedFrameTransformer>();
  auto sink = webrtc::make_ref_counted<RecordingSink>();
  transformer->RegisterTransformedFrameSinkCallback(sink, kSsrc);
  transformer->RegisterTransformedFrameCallback(sink);
  EXPECT_FALSE(transformer->HasObserver());

  transformer->Transform(std::make_unique<FakeVideoFrame>());
  transformer->Transform(std::make_unique<FakeAudioFrame>());
  EXPECT_EQ(sink->video_frames, 1);
  EXPECT_EQ(sink->audio_frames, 1);
}

TEST(EncodedFrameTransformerTest, FiltersCodecsAndOrdersPreviewDecode) {
  auto transformer =
      webrtc::make_ref_counted<libwebrtc::EncodedFrameTransformer>();
  auto sink = webrtc::make_ref_counted<RecordingSink>();
  transformer->RegisterTransformedFrameSinkCallback(sink, kSsrc);
  transformer->RegisterTransformedFrameCallback(sink);

  RecordingVideoObserver video_observer(sink.get());
  RecordingAudioObserver audio_observer;
  transformer->SetVideoObserver(&video_observer);
  transformer->SetAudioObserver(&audio_observer);
  EXPECT_TRUE(transformer->HasObserver());

  transformer->Transform(std::make_unique<FakeVideoFrame>());
  EXPECT_EQ(video_observer.frames, 1);
  EXPECT_EQ(video_observer.last_codec, libwebrtc::RTCEncodedVideoCodec::kH264);
  EXPECT_TRUE(video_observer.last_matches_payload);
  EXPECT_EQ(video_observer.last_timestamp, 4242u);
  EXPECT_EQ(sink->video_frames, 0);
  EXPECT_EQ(video_observer.sink_frames_at_call, 0);

  transformer->Transform(std::make_unique<FakeVideoFrame>(
      webrtc::VideoCodecType::kVideoCodecVP8, /*is_key_frame=*/false));
  EXPECT_EQ(video_observer.frames, 1);
  EXPECT_EQ(sink->video_frames, 0);

  transformer->Transform(std::make_unique<FakeAudioFrame>("audio/opus"));
  EXPECT_EQ(audio_observer.frames, 1);
  EXPECT_EQ(audio_observer.last_mime_type, "audio/opus");
  EXPECT_TRUE(audio_observer.last_matches_payload);
  EXPECT_EQ(sink->audio_frames, 0);

  transformer->Transform(std::make_unique<FakeAudioFrame>("audio/PCMU"));
  EXPECT_EQ(audio_observer.frames, 1);
  EXPECT_EQ(sink->audio_frames, 0);

  transformer->SetDecodeVideoFrames(true);
  transformer->Transform(std::make_unique<FakeVideoFrame>());
  EXPECT_EQ(video_observer.frames, 2);
  EXPECT_EQ(sink->video_frames, 1);
  EXPECT_EQ(video_observer.sink_frames_at_call, 0);

  // Non-H264 frames still bypass the observer but reach the preview decoder.
  transformer->Transform(std::make_unique<FakeVideoFrame>(
      webrtc::VideoCodecType::kVideoCodecVP8, /*is_key_frame=*/false));
  EXPECT_EQ(video_observer.frames, 2);
  EXPECT_EQ(sink->video_frames, 2);

  transformer->Transform(std::make_unique<FakeAudioFrame>("audio/opus"));
  EXPECT_EQ(audio_observer.frames, 2);
  EXPECT_EQ(sink->audio_frames, 0);
}

TEST(EncodedFrameTransformerTest, DetachWaitsForInFlightObserverCallback) {
  auto transformer =
      webrtc::make_ref_counted<libwebrtc::EncodedFrameTransformer>();
  std::mutex mutex;
  std::condition_variable cv;
  bool entered = false;
  bool release = false;
  BlockingVideoObserver observer(&mutex, &cv, &entered, &release);
  transformer->SetVideoObserver(&observer);

  std::thread encode_thread([&] {
    transformer->Transform(std::make_unique<FakeVideoFrame>());
  });
  {
    std::unique_lock<std::mutex> lock(mutex);
    cv.wait(lock, [&] { return entered; });
  }

  std::atomic<bool> detach_started{false};
  std::atomic<bool> detach_done{false};
  std::thread detach_thread([&] {
    detach_started.store(true);
    transformer->SetVideoObserver(nullptr);
    detach_done.store(true);
  });
  while (!detach_started.load()) {
    std::this_thread::yield();
  }
  std::this_thread::sleep_for(std::chrono::milliseconds(50));
  EXPECT_FALSE(detach_done.load());

  {
    std::lock_guard<std::mutex> lock(mutex);
    release = true;
  }
  cv.notify_all();
  encode_thread.join();
  detach_thread.join();
  EXPECT_TRUE(detach_done.load());
  EXPECT_FALSE(transformer->HasObserver());
}

TEST(EncodedFrameTransformerTest, DecoderCallbackRunsOutsideLocks) {
  auto transformer =
      webrtc::make_ref_counted<libwebrtc::EncodedFrameTransformer>();
  auto sink = webrtc::make_ref_counted<ReentrantSink>(transformer.get());
  transformer->RegisterTransformedFrameSinkCallback(sink, kSsrc);
  RecordingVideoObserver observer;
  transformer->SetVideoObserver(&observer);
  transformer->SetDecodeVideoFrames(true);

  transformer->Transform(std::make_unique<FakeVideoFrame>());
  EXPECT_EQ(observer.frames, 1);
  EXPECT_EQ(sink->frames, 1);
  EXPECT_FALSE(transformer->HasObserver());
}

}  // namespace
