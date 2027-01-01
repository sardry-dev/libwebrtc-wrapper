#ifndef LIB_WEBRTC_ENCODED_FRAME_TRANSFORMER_HXX
#define LIB_WEBRTC_ENCODED_FRAME_TRANSFORMER_HXX

#include "api/frame_transformer_interface.h"
#include "rtc_base/synchronization/mutex.h"
#include "rtc_rtp_receiver.h"

namespace libwebrtc {

// Forwards depacketized, still encoded frames to an observer. The receiver
// owns one instance and reuses it when the observer changes.
//
// Reentrancy: observer callbacks run while observer_mutex_ is held so that
// SetVideoObserver(nullptr)/SetAudioObserver(nullptr) returns only after an
// in-flight callback finishes. A callback must therefore not call
// SetVideoObserver/SetAudioObserver synchronously (directly or through
// SetEncoded*FrameObserver). It may call SetDecodeVideoFrames or
// RequestKeyFrame. Decoder callbacks (OnTransformedFrame) are invoked outside
// all transformer locks.
class EncodedFrameTransformer : public webrtc::FrameTransformerInterface {
 public:
  void SetVideoObserver(RTCEncodedVideoFrameObserver* observer);
  void SetAudioObserver(RTCEncodedAudioFrameObserver* observer);
  bool HasObserver() const;
  void SetDecodeVideoFrames(bool enabled);

  void Transform(
      std::unique_ptr<webrtc::TransformableFrameInterface> frame) override;
  void RegisterTransformedFrameCallback(webrtc::scoped_refptr<
      webrtc::TransformedFrameCallback> callback) override;
  void RegisterTransformedFrameSinkCallback(
      webrtc::scoped_refptr<webrtc::TransformedFrameCallback> callback,
      uint32_t ssrc) override;
  void UnregisterTransformedFrameCallback() override;
  void UnregisterTransformedFrameSinkCallback(uint32_t ssrc) override;

 private:
  // Protects observer pointers, decoder callbacks and decode_video_frames_.
  // Never held across external callbacks.
  mutable webrtc::Mutex mutex_;
  // Serializes observer installation/detach with observer callbacks so detach
  // waits for an in-flight callback. Lock order: observer_mutex_ before mutex_.
  mutable webrtc::Mutex observer_mutex_;
  RTCEncodedVideoFrameObserver* video_observer_ = nullptr;
  RTCEncodedAudioFrameObserver* audio_observer_ = nullptr;
  // The receiver's callbacks. They are used to pass frames through to the
  // decoder while no observer is installed.
  webrtc::scoped_refptr<webrtc::TransformedFrameCallback> video_callback_;
  webrtc::scoped_refptr<webrtc::TransformedFrameCallback> audio_callback_;
  // When true, video frames go to the decoder after the observer has seen
  // them. Protected by mutex_ like the members above.
  bool decode_video_frames_ = false;
};

}  // namespace libwebrtc

#endif  // LIB_WEBRTC_ENCODED_FRAME_TRANSFORMER_HXX
