#ifndef LIB_WEBRTC_VIDEO_SOURCE_IMPL_HXX
#define LIB_WEBRTC_VIDEO_SOURCE_IMPL_HXX

#include <cstdint>
#include <memory>
#include <mutex>

#include "api/media_stream_interface.h"
#include "media/base/video_broadcaster.h"
#include "media/base/video_source_base.h"
#include "rtc_peerconnection_factory_impl.h"
#include "rtc_video_frame.h"
#include "rtc_video_source.h"
#include "rtc_video_track.h"
#include "src/internal/video_capturer.h"

namespace libwebrtc {

class RTCVideoSourceImpl : public RTCVideoSource {
 public:
  // For desktop sources. `capturer` is owned by `video_source_track` and only
  // runs processors. OnCapturedFrame is a no-op for instances created via this
  // constructor since the frames come from the screen.
  RTCVideoSourceImpl(
      webrtc::scoped_refptr<webrtc::VideoTrackSourceInterface> video_source_track,
      webrtc::internal::VideoCapturer* capturer);

  // For sources backed by a libwebrtc internal::VideoCapturer (the regular
  // CapturerTrackSource path). OnCapturedFrame forwards user-supplied frames
  // through the capturer's broadcast pipeline.
  RTCVideoSourceImpl(
      webrtc::scoped_refptr<webrtc::VideoTrackSourceInterface> video_source_track,
      std::shared_ptr<webrtc::internal::VideoCapturer> capturer);

  virtual ~RTCVideoSourceImpl();

  virtual webrtc::scoped_refptr<webrtc::VideoTrackSourceInterface>
  rtc_source_track() {
    return rtc_source_track_;
  }

  void OnCapturedFrame(scoped_refptr<RTCVideoFrame> frame) override;

  SourceType GetSourceType() const override {
    return type_;
  }

  void AddProcessor(RTCVideoProcessor* processor) override;

  void RemoveProcessor(RTCVideoProcessor* processor) override;

 private:
  webrtc::scoped_refptr<webrtc::VideoTrackSourceInterface> rtc_source_track_;
  // Receives frames from OnCapturedFrame. Null for desktop sources.
  std::shared_ptr<webrtc::internal::VideoCapturer> capturer_;
  // Runs the processors.
  webrtc::internal::VideoCapturer* processing_capturer_ = nullptr;
  SourceType type_ = SourceType::kPlatformDevice;

  // State for deriving a strictly increasing NTP timestamp from the sender's
  // 90 kHz RTP timestamps (encoded relay frames). The anchor plus unwrapped
  // cumulative ticks keeps the NTP clock at the sender's rate without per-frame
  // rounding drift. Frames without an RTP timestamp keep the plain capture-time
  // behavior.
  std::mutex ntp_mutex_;
  bool has_ntp_anchor_ = false;
  int64_t base_ntp_ms_ = 0;
  uint32_t last_rtp_timestamp_ = 0;
  uint64_t total_rtp_ticks_ = 0;
  int64_t last_ntp_ms_ = 0;
  uint64_t next_encoded_sequence_ = 0;
  uint64_t ts_backward_count_ = 0;
  uint64_t ts_large_gap_count_ = 0;
  uint64_t ts_clamp_1ms_count_ = 0;
};
}  // namespace libwebrtc

#endif  // LIB_WEBRTC_VIDEO_SOURCE_IMPL_HXX
