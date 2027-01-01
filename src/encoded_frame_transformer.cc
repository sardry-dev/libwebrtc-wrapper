#include "encoded_frame_transformer.h"

#include <cctype>
#include <string>
#include <utility>

namespace libwebrtc {

namespace {

RTCEncodedVideoCodec ToEncodedVideoCodec(webrtc::VideoCodecType type) {
  switch (type) {
    case webrtc::VideoCodecType::kVideoCodecH264:
      return RTCEncodedVideoCodec::kH264;
    default:
      return RTCEncodedVideoCodec::kUnknown;
  }
}

bool IsOpusMimeType(const std::string& mime_type) {
  std::string lower = mime_type;
  for (char& c : lower) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return lower == "audio/opus";
}

}  // namespace

void EncodedFrameTransformer::SetVideoObserver(
    RTCEncodedVideoFrameObserver* observer) {
  webrtc::MutexLock observer_lock(&observer_mutex_);
  webrtc::MutexLock lock(&mutex_);
  video_observer_ = observer;
}

void EncodedFrameTransformer::SetAudioObserver(
    RTCEncodedAudioFrameObserver* observer) {
  webrtc::MutexLock observer_lock(&observer_mutex_);
  webrtc::MutexLock lock(&mutex_);
  audio_observer_ = observer;
}

bool EncodedFrameTransformer::HasObserver() const {
  webrtc::MutexLock lock(&mutex_);
  return video_observer_ != nullptr || audio_observer_ != nullptr;
}

void EncodedFrameTransformer::SetDecodeVideoFrames(bool enabled) {
  webrtc::MutexLock lock(&mutex_);
  decode_video_frames_ = enabled;
}

void EncodedFrameTransformer::Transform(
    std::unique_ptr<webrtc::TransformableFrameInterface> frame) {
  if (!frame) {
    return;
  }

  if (auto* video_frame =
          dynamic_cast<webrtc::TransformableVideoFrameInterface*>(
              frame.get())) {
    RTCEncodedVideoFrameObserver* observer = nullptr;
    webrtc::scoped_refptr<webrtc::TransformedFrameCallback> callback;
    bool decode_video_frames = false;
    bool forward_to_decoder = false;
    {
      // observer_mutex_ keeps the observer alive for the duration of the
      // callback: SetVideoObserver(nullptr) waits here before returning.
      // mutex_ is released before invoking any external callback.
      webrtc::MutexLock observer_lock(&observer_mutex_);
      {
        webrtc::MutexLock lock(&mutex_);
        observer = video_observer_;
        callback = video_callback_;
        decode_video_frames = decode_video_frames_;
        forward_to_decoder = !observer && callback.get() != nullptr;
      }
      if (observer) {
        const webrtc::VideoFrameMetadata metadata = video_frame->Metadata();
        const std::span<const uint8_t> data = video_frame->GetData();
        const RTCEncodedVideoCodec codec =
            ToEncodedVideoCodec(video_frame->header().codec);
        if (codec == RTCEncodedVideoCodec::kH264) {
          observer->OnEncodedVideoFrame(
              data.data(), data.size(), codec, video_frame->IsKeyFrame(),
              metadata.GetWidth(), metadata.GetHeight(),
              video_frame->GetTimestamp());
        }
        // Preview decoding: the relay has had the frame, so the receiver's
        // own decoder may see it too. Non-H264 frames never reach the
        // observer, but still reach the decoder when preview decoding is on.
        forward_to_decoder = decode_video_frames && callback.get() != nullptr;
      }
    }
    if (forward_to_decoder) {
      // WebRTC does not accept nullptr in SetFrameTransformer: it builds a
      // delegate and dereferences the transformer in Init(). Keep the
      // transformer installed and hand the frame back to the decoder instead.
      // The decoder callback runs outside all transformer locks.
      callback->OnTransformedFrame(std::move(frame));
    }
    return;
  }

  if (auto* audio_frame =
          dynamic_cast<webrtc::TransformableAudioFrameInterface*>(
              frame.get())) {
    RTCEncodedAudioFrameObserver* observer = nullptr;
    webrtc::scoped_refptr<webrtc::TransformedFrameCallback> callback;
    bool forward_to_decoder = false;
    {
      webrtc::MutexLock observer_lock(&observer_mutex_);
      {
        webrtc::MutexLock lock(&mutex_);
        observer = audio_observer_;
        callback = audio_callback_;
        forward_to_decoder = !observer && callback.get() != nullptr;
      }
      if (observer) {
        const std::span<const uint8_t> data = audio_frame->GetData();
        const std::string mime_type = audio_frame->GetMimeType();
        if (IsOpusMimeType(mime_type)) {
          observer->OnEncodedAudioFrame(data.data(), data.size(),
                                        mime_type.c_str(),
                                        audio_frame->GetTimestamp());
        }
      }
    }
    if (forward_to_decoder) {
      callback->OnTransformedFrame(std::move(frame));
    }
  }
}

void EncodedFrameTransformer::RegisterTransformedFrameCallback(
    webrtc::scoped_refptr<webrtc::TransformedFrameCallback> callback) {
  webrtc::MutexLock lock(&mutex_);
  audio_callback_ = std::move(callback);
}

void EncodedFrameTransformer::RegisterTransformedFrameSinkCallback(
    webrtc::scoped_refptr<webrtc::TransformedFrameCallback> callback,
    uint32_t /*ssrc*/) {
  webrtc::MutexLock lock(&mutex_);
  video_callback_ = std::move(callback);
}

void EncodedFrameTransformer::UnregisterTransformedFrameCallback() {
  webrtc::MutexLock lock(&mutex_);
  audio_callback_ = nullptr;
}

void EncodedFrameTransformer::UnregisterTransformedFrameSinkCallback(
    uint32_t /*ssrc*/) {
  webrtc::MutexLock lock(&mutex_);
  video_callback_ = nullptr;
}

}  // namespace libwebrtc
