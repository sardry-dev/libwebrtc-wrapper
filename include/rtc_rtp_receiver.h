#ifndef LIB_WEBRTC_RTP_RECEIVER_HXX
#define LIB_WEBRTC_RTP_RECEIVER_HXX

#include "base/refcount.h"
#include "base/scoped_ref_ptr.h"
#include "rtc_rtp_parameters.h"
#include "rtc_types.h"

// #include "rtc_frame_decryptor.h"
// #include "rtc_frame_encryptor.h"

namespace libwebrtc {

class RTCMediaTrack;
class RTCMediaStream;
class RTCDtlsTransport;

class RTCRtpReceiverObserver {
 public:
  virtual void OnFirstPacketReceived(RTCMediaType media_type) = 0;

 protected:
  virtual ~RTCRtpReceiverObserver() {}
};

// Receives encoded video frames from an RTCRtpReceiver without decoding them.
// H.264 frames are Annex B. `data` is only valid for the duration of the
// callback. A receiver can have only one frame transformer, so this cannot be
// used together with E2EE on the same receiver.
//
// The callback runs on WebRTC's network thread and must not call
// SetEncodedVideoFrameObserver synchronously, because detaching waits for an
// in-flight callback to finish.
class RTCEncodedVideoFrameObserver {
 public:
  virtual void OnEncodedVideoFrame(const uint8_t* data, size_t size,
                                   RTCEncodedVideoCodec codec,
                                   bool is_key_frame, int width, int height,
                                   uint32_t rtp_timestamp) = 0;

 protected:
  virtual ~RTCEncodedVideoFrameObserver() {}
};

// Receives encoded audio frames from an RTCRtpReceiver without decoding them.
// `data` and `mime_type` (for example "audio/opus") are only valid for the
// duration of the callback. The receiver does not play the stream while an
// observer is set. The callback runs on WebRTC's network thread and must not
// call SetEncodedAudioFrameObserver synchronously.
class RTCEncodedAudioFrameObserver {
 public:
  virtual void OnEncodedAudioFrame(const uint8_t* data, size_t size,
                                   const char* mime_type,
                                   uint32_t rtp_timestamp) = 0;

 protected:
  virtual ~RTCEncodedAudioFrameObserver() {}
};

class RTCRtpReceiver : public RefCountInterface {
 public:
  virtual scoped_refptr<RTCMediaTrack> track() const = 0;

  virtual scoped_refptr<RTCDtlsTransport> dtls_transport() const = 0;

  virtual const vector<string> stream_ids() const = 0;

  virtual vector<scoped_refptr<RTCMediaStream>> streams() const = 0;

  virtual RTCMediaType media_type() const = 0;

  virtual const string id() const = 0;

  virtual scoped_refptr<RTCRtpParameters> parameters() const = 0;

  virtual bool set_parameters(scoped_refptr<RTCRtpParameters> parameters) = 0;

  virtual void SetObserver(RTCRtpReceiverObserver* observer) = 0;

  virtual void SetJitterBufferMinimumDelay(double delay_seconds) = 0;

  // Installs `observer` between the depacketizer and the decoder. While it is
  // set the receiver does not deliver frames to the decoder, so the observer
  // must forward or consume them. Pass nullptr to detach it; detaching waits
  // for an in-flight observer callback to finish. Only H.264 frames are
  // delivered to the observer.
  //
  // WebRTC supports one frame transformer per receiver. Installing this one
  // replaces (and is replaced by) the E2EE receiver transformer.
  virtual void SetEncodedVideoFrameObserver(
      RTCEncodedVideoFrameObserver* observer) = 0;

  // Installs `observer` between the depacketizer and the decoder. While it is
  // set the receiver does not play the stream, so the observer must forward or
  // consume the frames. Pass nullptr to detach it; detaching waits for an
  // in-flight observer callback to finish. Only Opus audio frames are
  // delivered to the observer.
  //
  // Like the video observer, this replaces (and is replaced by) the E2EE
  // receiver transformer.
  virtual void SetEncodedAudioFrameObserver(
      RTCEncodedAudioFrameObserver* observer) = 0;

  // Asks the sender for a key frame. The current WebRTC API at this milestone
  // does not expose the PLI path, so implementations are best effort.
  virtual void RequestKeyFrame() = 0;

  // While an encoded video frame observer is set, also forward every video
  // frame to the receiver's decoder after the observer has seen it. This is
  // how a receiver fed by an encoded relay can still render its own media
  // track without building a second decoder. Decoding is off by default and
  // costs CPU for every frame. It does not change the frames handed to the
  // observer: the observer callback runs first either way.
  virtual void SetEncodedVideoFrameDecodingEnabled(bool enabled) = 0;

  // virtual Vector<RtpSource> GetSources() const = 0;

  // virtual void SetFrameDecryptor(
  //    scoped_refptr<FrameDecryptor> frame_decryptor);

  // virtual scoped_refptr<FrameDecryptor> GetFrameDecryptor() const = 0;

  // virtual void SetDepacketizerToDecoderFrameTransformer(
  //    scoped_refptr<FrameTransformerInterface> frame_transformer) = 0;
};

}  // namespace libwebrtc

#endif  // !LIB_WEBRTC_RTP_RECEIVER_H_