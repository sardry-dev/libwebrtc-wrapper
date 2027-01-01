#ifndef LIB_WEBRTC_VIDEO_FRAME_IMPL_HXX
#define LIB_WEBRTC_VIDEO_FRAME_IMPL_HXX

#include "api/video/i420_buffer.h"
#include "api/video/video_frame_buffer.h"
#include "api/video/video_rotation.h"
#include <string>
#include <vector>
#include "common_video/include/video_frame_buffer.h"
#include "rtc_video_frame.h"

namespace libwebrtc {

// A kNative buffer that owns an encoded access unit. It deliberately has no
// I420 representation, so nothing may scale or convert it.
class EncodedVideoFrameBuffer : public webrtc::VideoFrameBuffer {
 public:
  EncodedVideoFrameBuffer(std::vector<uint8_t> data,
                          RTCEncodedVideoCodec codec, int width, int height,
                          bool is_key_frame)
      : data_(std::move(data)),
        codec_(codec),
        width_(width),
        height_(height),
        is_key_frame_(is_key_frame) {}

  Type type() const override { return Type::kNative; }
  int width() const override { return width_; }
  int height() const override { return height_; }

  // Encoded frames are kNative access units with no I420 representation.
  // Relayed frames are never converted: the passthrough EncoderInfo contract
  // reports scaling_settings = kOff, requested_resolution_alignment = 1 and
  // supports_native_handle = true, and VideoCapturer plus the passthrough
  // encoder handle kNative buffers directly without calling ToI420(). The
  // wrapper's own accessors also check for a null I420 buffer (DataY/DataU/
  // DataV/Stride*/ConvertToARGB). Returning nullptr here makes any accidental
  // pixel conversion fail explicitly instead of treating the compressed
  // bitstream as image planes.
  webrtc::scoped_refptr<webrtc::I420BufferInterface> ToI420() override {
    return nullptr;
  }

  // Returning the same buffer for an identity crop/scale keeps WebRTC's
  // unchanged-frame path working without inventing an I420 conversion. Actual
  // cropping or scaling cannot be performed on an encoded access unit, so
  // those requests still fail by returning nullptr.
  webrtc::scoped_refptr<webrtc::VideoFrameBuffer> CropAndScale(
      int offset_x, int offset_y, int crop_width, int crop_height,
      int scaled_width, int scaled_height) override {
    if (offset_x == 0 && offset_y == 0 && width_ > 0 && height_ > 0 &&
        crop_width == width_ && crop_height == height_ &&
        scaled_width == width_ && scaled_height == height_) {
      return webrtc::scoped_refptr<webrtc::VideoFrameBuffer>(this);
    }
    return nullptr;
  }

  std::string storage_representation() const override {
    return "EncodedVideoFrameBuffer";
  }

  const std::vector<uint8_t>& data() const { return data_; }
  RTCEncodedVideoCodec codec() const { return codec_; }
  bool is_key_frame() const { return is_key_frame_; }

  uint64_t source_sequence() const { return source_sequence_; }
  void set_source_sequence(uint64_t source_sequence) {
    source_sequence_ = source_sequence;
  }

  void SetKeyFrameRequestCallback(
      scoped_refptr<RTCKeyFrameRequestSink> sink) {
    key_frame_sink_ = std::move(sink);
  }
  void RequestKeyFrame() const {
    if (key_frame_sink_) {
      key_frame_sink_->OnKeyFrameRequest();
    }
  }

 private:
  std::vector<uint8_t> data_;
  RTCEncodedVideoCodec codec_;
  int width_;
  int height_;
  bool is_key_frame_;
  uint64_t source_sequence_ = 0;
  scoped_refptr<RTCKeyFrameRequestSink> key_frame_sink_;
};

class VideoFrameBufferImpl : public RTCVideoFrame {
 public:
  VideoFrameBufferImpl(
      webrtc::scoped_refptr<webrtc::VideoFrameBuffer> frame_buffer);
  VideoFrameBufferImpl(webrtc::scoped_refptr<webrtc::I420Buffer> frame_buffer);

  virtual ~VideoFrameBufferImpl();

  scoped_refptr<RTCVideoFrame> Copy() override;

 public:
  int width() const override;

  int height() const override;

  const uint8_t* DataY() const override;

  const uint8_t* DataU() const override;

  const uint8_t* DataV() const override;

  int StrideY() const override;

  int StrideU() const override;

  int StrideV() const override;

  int ConvertToARGB(Type type, uint8_t* dst_argb, int dst_stride_argb,
                    int dest_width, int dest_height) override;

  bool is_encoded() const override;

  void SetKeyFrameRequestCallback(
      scoped_refptr<RTCKeyFrameRequestSink> sink) override;

  webrtc::scoped_refptr<webrtc::VideoFrameBuffer> buffer() { return buffer_; }

  // Sender's 90 kHz RTP timestamp for frames created by CreateEncoded().
  // `has_rtp_timestamp()` distinguishes an explicit timestamp of 0 from a
  // frame that did not carry one.
  uint32_t rtp_timestamp() const { return rtp_timestamp_; }
  void set_rtp_timestamp(uint32_t rtp_timestamp) {
    rtp_timestamp_ = rtp_timestamp;
  }
  bool has_rtp_timestamp() const { return has_rtp_timestamp_; }
  void set_has_rtp_timestamp(bool has_rtp_timestamp) {
    has_rtp_timestamp_ = has_rtp_timestamp;
  }

  // System monotonic clock, same timebase as webrtc::TimeMicros().
  int64_t timestamp_us() const { return timestamp_us_; }
  void set_timestamp_us(int64_t timestamp_us) { timestamp_us_ = timestamp_us; }

  virtual RTCVideoFrame::VideoRotation rotation() override;

  webrtc::VideoRotation rtc_rotation() const { return rotation_; }

  void set_rotation(webrtc::VideoRotation rotation) { rotation_ = rotation; }

 private:
  webrtc::scoped_refptr<webrtc::VideoFrameBuffer> buffer_;
  uint32_t rtp_timestamp_ = 0;
  bool has_rtp_timestamp_ = false;
  int64_t timestamp_us_ = 0;
  webrtc::VideoRotation rotation_ = webrtc::kVideoRotation_0;
};

}  // namespace libwebrtc

#endif  // LIB_WEBRTC_VIDEO_FRAME_IMPL_HXX
