#ifndef LIB_WEBRTC_RTC_VIDEO_FRAME_HXX
#define LIB_WEBRTC_RTC_VIDEO_FRAME_HXX

#include <cstdint>

#include "rtc_types.h"

namespace libwebrtc {

// Ref-counted sink invoked when a downstream encoder needs a key frame from
// the sender. The plugin and this library are compiled with different C++
// standard libraries, so only interface pointers may travel between them; a
// std::function built on one side would be read with the other side's layout.
// Callers keep the sink alive through the frame's reference.
class RTCKeyFrameRequestSink : public RefCountInterface {
 public:
  virtual void OnKeyFrameRequest() = 0;

 protected:
  ~RTCKeyFrameRequestSink() override {}
};

class RTCVideoFrame : public RefCountInterface {
 public:
  enum class Type { kARGB, kBGRA, kABGR, kRGBA };

  enum VideoRotation {
    kVideoRotation_0 = 0,
    kVideoRotation_90 = 90,
    kVideoRotation_180 = 180,
    kVideoRotation_270 = 270
  };

 public:
  LIB_WEBRTC_API static scoped_refptr<RTCVideoFrame> Create(
      int width, int height, const uint8_t* buffer, int length);

  LIB_WEBRTC_API static scoped_refptr<RTCVideoFrame> Create(
      int width, int height, const uint8_t* data_y, int stride_y,
      const uint8_t* data_u, int stride_u, const uint8_t* data_v, int stride_v);

  // Wraps an encoded access unit in a frame whose buffer type is kNative. The
  // frame cannot be converted to I420; it is meant to be passed through to a
  // passthrough encoder. Only H.264 is accepted: the data is Annex B and, when
  // width or height is 0, the SPS in the data fills them in. `rtp_timestamp` is
  // the sender's 90 kHz RTP timestamp; a nonzero value is preserved through
  // the local video source so the passthrough encoder can derive strictly
  // increasing frame timestamps from it.
  LIB_WEBRTC_API static scoped_refptr<RTCVideoFrame> CreateEncoded(
      const uint8_t* data, size_t size, RTCEncodedVideoCodec codec, int width,
      int height, bool is_key_frame, VideoRotation rotation,
      uint32_t rtp_timestamp = 0);

  virtual scoped_refptr<RTCVideoFrame> Copy() = 0;

  // True for frames created by CreateEncoded(). DataY/DataU/DataV return
  // nullptr and ConvertToARGB() returns -1 for such frames.
  virtual bool is_encoded() const { return false; }

  // Installs the sink invoked when a downstream encoder needs a key frame
  // from the sender. Only frames created by CreateEncoded() use it. The sink
  // must outlive the frame's references; passing the ref-counted pointer here
  // gives the frame one, so it stays alive as long as the buffer does.
  virtual void SetKeyFrameRequestCallback(
      scoped_refptr<RTCKeyFrameRequestSink> /*sink*/) {}

  // The resolution of the frame in pixels. For formats where some planes are
  // subsampled, this is the highest-resolution plane.
  virtual int width() const = 0;
  virtual int height() const = 0;

  virtual VideoRotation rotation() = 0;

  // Returns pointer to the pixel data for a given plane. The memory is owned by
  // the VideoFrameBuffer object and must not be freed by the caller.
  virtual const uint8_t* DataY() const = 0;
  virtual const uint8_t* DataU() const = 0;
  virtual const uint8_t* DataV() const = 0;

  // Returns the number of bytes between successive rows for a given plane.
  virtual int StrideY() const = 0;
  virtual int StrideU() const = 0;
  virtual int StrideV() const = 0;

  virtual int ConvertToARGB(Type type, uint8_t* dst_argb, int dst_stride_argb,
                            int dest_width, int dest_height) = 0;

 protected:
  virtual ~RTCVideoFrame() {}
};

}  // namespace libwebrtc

#endif  // LIB_WEBRTC_RTC_VIDEO_FRAME_HXX
