#include "rtc_video_frame_impl.h"

#include "api/make_ref_counted.h"
#include "api/video/i420_buffer.h"
#include "common_video/h264/h264_common.h"
#include "common_video/h264/sps_parser.h"
#include "libyuv/convert_argb.h"
#include "libyuv/convert_from.h"
#include "rtc_base/checks.h"
#include "rtc_base/logging.h"

namespace libwebrtc {

VideoFrameBufferImpl::VideoFrameBufferImpl(
    webrtc::scoped_refptr<webrtc::VideoFrameBuffer> frame_buffer)
    : buffer_(frame_buffer) {}

VideoFrameBufferImpl::VideoFrameBufferImpl(
    webrtc::scoped_refptr<webrtc::I420Buffer> frame_buffer)
    : buffer_(frame_buffer) {}

VideoFrameBufferImpl::~VideoFrameBufferImpl() {}

scoped_refptr<RTCVideoFrame> VideoFrameBufferImpl::Copy() {
  scoped_refptr<VideoFrameBufferImpl> frame =
      scoped_refptr<VideoFrameBufferImpl>(
          new RefCountedObject<VideoFrameBufferImpl>(buffer_));
  frame->rtp_timestamp_ = rtp_timestamp_;
  frame->has_rtp_timestamp_ = has_rtp_timestamp_;
  frame->rotation_ = rotation_;
  frame->timestamp_us_ = timestamp_us_;
  return frame;
}

int VideoFrameBufferImpl::width() const { return buffer_->width(); }

int VideoFrameBufferImpl::height() const { return buffer_->height(); }

bool VideoFrameBufferImpl::is_encoded() const {
  return buffer_->type() == webrtc::VideoFrameBuffer::Type::kNative;
}

void VideoFrameBufferImpl::SetKeyFrameRequestCallback(
    scoped_refptr<RTCKeyFrameRequestSink> sink) {
  auto* encoded = dynamic_cast<EncodedVideoFrameBuffer*>(buffer_.get());
  if (encoded) {
    encoded->SetKeyFrameRequestCallback(std::move(sink));
  }
}

const uint8_t* VideoFrameBufferImpl::DataY() const {
  const webrtc::I420BufferInterface* i420 = buffer_->GetI420();
  return i420 ? i420->DataY() : nullptr;
}

const uint8_t* VideoFrameBufferImpl::DataU() const {
  const webrtc::I420BufferInterface* i420 = buffer_->GetI420();
  return i420 ? i420->DataU() : nullptr;
}

const uint8_t* VideoFrameBufferImpl::DataV() const {
  const webrtc::I420BufferInterface* i420 = buffer_->GetI420();
  return i420 ? i420->DataV() : nullptr;
}

int VideoFrameBufferImpl::StrideY() const {
  const webrtc::I420BufferInterface* i420 = buffer_->GetI420();
  return i420 ? i420->StrideY() : 0;
}

int VideoFrameBufferImpl::StrideU() const {
  const webrtc::I420BufferInterface* i420 = buffer_->GetI420();
  return i420 ? i420->StrideU() : 0;
}

int VideoFrameBufferImpl::StrideV() const {
  const webrtc::I420BufferInterface* i420 = buffer_->GetI420();
  return i420 ? i420->StrideV() : 0;
}

int VideoFrameBufferImpl::ConvertToARGB(Type type, uint8_t* dst_buffer,
                                        int dst_stride, int dest_width,
                                        int dest_height) {
  if (is_encoded()) {
    return -1;
  }
  const webrtc::I420BufferInterface* i420_interface = buffer_->GetI420();
  if (!i420_interface) {
    return -1;
  }
  webrtc::scoped_refptr<webrtc::I420Buffer> i420 =
      webrtc::I420Buffer::Rotate(*i420_interface, rotation_);

  webrtc::scoped_refptr<webrtc::I420Buffer> dest =
      webrtc::I420Buffer::Create(dest_width, dest_height);

  dest->ScaleFrom(*i420.get());
  int buf_size = dest->width() * dest->height() * (32 >> 3);
  switch (type) {
    case libwebrtc::RTCVideoFrame::Type::kARGB:
      libyuv::I420ToARGB(dest->DataY(), dest->StrideY(), dest->DataU(),
                         dest->StrideU(), dest->DataV(), dest->StrideV(),
                         dst_buffer, dest->width() * 32 / 8, dest->width(),
                         dest->height());
      break;
    case libwebrtc::RTCVideoFrame::Type::kBGRA:
      libyuv::I420ToBGRA(dest->DataY(), dest->StrideY(), dest->DataU(),
                         dest->StrideU(), dest->DataV(), dest->StrideV(),
                         dst_buffer, dest->width() * 32 / 8, dest->width(),
                         dest->height());
      break;
    case libwebrtc::RTCVideoFrame::Type::kABGR:
      libyuv::I420ToABGR(dest->DataY(), dest->StrideY(), dest->DataU(),
                         dest->StrideU(), dest->DataV(), dest->StrideV(),
                         dst_buffer, dest->width() * 32 / 8, dest->width(),
                         dest->height());
      break;
    case libwebrtc::RTCVideoFrame::Type::kRGBA:
      libyuv::I420ToRGBA(dest->DataY(), dest->StrideY(), dest->DataU(),
                         dest->StrideU(), dest->DataV(), dest->StrideV(),
                         dst_buffer, dest->width() * 32 / 8, dest->width(),
                         dest->height());
      break;
    default:
      break;
  }
  return buf_size;
}

libwebrtc::RTCVideoFrame::VideoRotation VideoFrameBufferImpl::rotation() {
  switch (rotation_) {
    case webrtc::kVideoRotation_0:
      return RTCVideoFrame::kVideoRotation_0;
    case webrtc::kVideoRotation_90:
      return RTCVideoFrame::kVideoRotation_90;
    case webrtc::kVideoRotation_180:
      return RTCVideoFrame::kVideoRotation_180;
    case webrtc::kVideoRotation_270:
      return RTCVideoFrame::kVideoRotation_270;
    default:
      break;
  }
  return RTCVideoFrame::kVideoRotation_0;
}

scoped_refptr<RTCVideoFrame> RTCVideoFrame::Create(int width, int height,
                                                   const uint8_t* buffer,
                                                   int length) {
  int stride_y = width;
  int stride_uv = (width + 1) / 2;

  int size_y = stride_y * height;
  int size_u = stride_uv * height / 2;
  // int size_v = size_u;

  RTC_DCHECK(length == (width * height * 3) / 2);

  const uint8_t* data_y = buffer;
  const uint8_t* data_u = buffer + size_y;
  const uint8_t* data_v = buffer + size_y + size_u;

  webrtc::scoped_refptr<webrtc::I420Buffer> i420_buffer = webrtc::I420Buffer::Copy(
      width, height, data_y, stride_y, data_u, stride_uv, data_v, stride_uv);

  scoped_refptr<VideoFrameBufferImpl> frame =
      scoped_refptr<VideoFrameBufferImpl>(
          new RefCountedObject<VideoFrameBufferImpl>(i420_buffer));
  return frame;
}

scoped_refptr<RTCVideoFrame> RTCVideoFrame::Create(
    int width, int height, const uint8_t* data_y, int stride_y,
    const uint8_t* data_u, int stride_u, const uint8_t* data_v, int stride_v) {
  webrtc::scoped_refptr<webrtc::I420Buffer> i420_buffer = webrtc::I420Buffer::Copy(
      width, height, data_y, stride_y, data_u, stride_u, data_v, stride_v);

  scoped_refptr<VideoFrameBufferImpl> frame =
      scoped_refptr<VideoFrameBufferImpl>(
          new RefCountedObject<VideoFrameBufferImpl>(i420_buffer));
  return frame;
}

scoped_refptr<RTCVideoFrame> RTCVideoFrame::CreateEncoded(
    const uint8_t* data_ptr, size_t size, RTCEncodedVideoCodec codec,
    int width, int height, bool is_key_frame, VideoRotation rotation,
    uint32_t rtp_timestamp) {
  if (data_ptr == nullptr || size == 0 ||
      codec != RTCEncodedVideoCodec::kH264) {
    return nullptr;
  }

  std::vector<uint8_t> data(data_ptr, data_ptr + size);
  if (width <= 0 || height <= 0) {
    const std::span<const uint8_t> span(data);
    for (const webrtc::H264::NaluIndex& nalu :
         webrtc::H264::FindNaluIndices(span)) {
      if (nalu.payload_start_offset >= data.size() ||
          webrtc::H264::ParseNaluType(data[nalu.payload_start_offset]) !=
              webrtc::H264::kSps) {
        continue;
      }
      const std::span<const uint8_t> sps(
          data.data() + nalu.payload_start_offset, nalu.payload_size);
      const std::optional<webrtc::SpsParser::SpsState> parsed =
          webrtc::SpsParser::ParseSps(sps);
      if (parsed) {
        width = static_cast<int>(parsed->width);
        height = static_cast<int>(parsed->height);
        break;
      }
    }
  }
  if (width <= 0 || height <= 0) {
    return nullptr;
  }

  webrtc::scoped_refptr<EncodedVideoFrameBuffer> buffer =
      webrtc::make_ref_counted<EncodedVideoFrameBuffer>(
          std::move(data), codec, width, height, is_key_frame);
  webrtc::scoped_refptr<webrtc::VideoFrameBuffer> frame_buffer = buffer;
  scoped_refptr<VideoFrameBufferImpl> frame =
      scoped_refptr<VideoFrameBufferImpl>(
          new RefCountedObject<VideoFrameBufferImpl>(frame_buffer));

  switch (rotation) {
    case RTCVideoFrame::kVideoRotation_90:
      frame->set_rotation(webrtc::kVideoRotation_90);
      break;
    case RTCVideoFrame::kVideoRotation_180:
      frame->set_rotation(webrtc::kVideoRotation_180);
      break;
    case RTCVideoFrame::kVideoRotation_270:
      frame->set_rotation(webrtc::kVideoRotation_270);
      break;
    default:
      frame->set_rotation(webrtc::kVideoRotation_0);
      break;
  }
  frame->set_rtp_timestamp(rtp_timestamp);
  frame->set_has_rtp_timestamp(true);
  return frame;
}

}  // namespace libwebrtc
