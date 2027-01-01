#include "rtc_video_source_impl.h"

#include "api/video/video_frame.h"
#include "modules/video_capture/video_capture_factory.h"
#include "rtc_base/logging.h"
#include "rtc_base/time_utils.h"
#include "rtc_video_frame_impl.h"
#include "system_wrappers/include/clock.h"

namespace libwebrtc {

RTCVideoSourceImpl::RTCVideoSourceImpl(
    webrtc::scoped_refptr<webrtc::VideoTrackSourceInterface> rtc_source_track,
    webrtc::internal::VideoCapturer* capturer)
    : rtc_source_track_(rtc_source_track), processing_capturer_(capturer) {
  RTC_LOG(LS_INFO) << __FUNCTION__ << ": ctor ";
}

RTCVideoSourceImpl::RTCVideoSourceImpl(
    webrtc::scoped_refptr<webrtc::VideoTrackSourceInterface> rtc_source_track,
    std::shared_ptr<webrtc::internal::VideoCapturer> capturer)
    : rtc_source_track_(rtc_source_track),
      capturer_(std::move(capturer)),
      processing_capturer_(capturer_.get()) {
  type_ = SourceType::kCustom;
  RTC_LOG(LS_INFO) << __FUNCTION__ << ": ctor (with capturer)";
}

RTCVideoSourceImpl::~RTCVideoSourceImpl() {
  RTC_LOG(LS_INFO) << __FUNCTION__ << ": dtor ";
}

void RTCVideoSourceImpl::OnCapturedFrame(scoped_refptr<RTCVideoFrame> frame) {
  if (!frame || !capturer_) {
    return;
  }

  // The public RTCVideoFrame is always backed by VideoFrameBufferImpl, so we
  // can recover the native buffer/rotation/timestamp without copying.
  VideoFrameBufferImpl* impl = static_cast<VideoFrameBufferImpl*>(frame.get());

  int64_t timestamp_us = impl->timestamp_us();
  if (timestamp_us == 0) {
    timestamp_us = webrtc::TimeMicros();
  }

  // VideoStreamEncoder derives the frame's NTP timestamp from its arrival time
  // when ntp_time_ms is unset, which drops frames that arrive within the same
  // millisecond. Encoded relay frames carry the sender's 90 kHz RTP timestamp,
  // so derive a strictly increasing NTP timestamp from it instead.
  auto* encoded_buffer =
      dynamic_cast<EncodedVideoFrameBuffer*>(impl->buffer().get());
  const bool has_rtp_timestamp = impl->has_rtp_timestamp();
  const uint32_t rtp_timestamp = impl->rtp_timestamp();
  int64_t ntp_time_ms = 0;
  if (has_rtp_timestamp) {
    bool log_backward = false;
    bool log_large_gap = false;
    bool log_clamp_1ms = false;
    uint32_t prev_rtp_ts = 0;
    uint32_t raw_delta_ticks = 0;
    uint64_t backward_count = 0;
    uint64_t large_gap_count = 0;
    uint64_t clamp_count = 0;
    uint64_t seq = 0;
    {
      std::lock_guard<std::mutex> lock(ntp_mutex_);
      if (encoded_buffer) {
        seq = ++next_encoded_sequence_;
        encoded_buffer->set_source_sequence(seq);
      }
      if (!has_ntp_anchor_) {
        base_ntp_ms_ =
            webrtc::Clock::GetRealTimeClock()->CurrentNtpInMilliseconds();
        last_rtp_timestamp_ = rtp_timestamp;
        total_rtp_ticks_ = 0;
        last_ntp_ms_ = base_ntp_ms_;
        has_ntp_anchor_ = true;
      } else {
        prev_rtp_ts = last_rtp_timestamp_;
        raw_delta_ticks = rtp_timestamp - last_rtp_timestamp_;
        uint32_t delta_ticks = raw_delta_ticks;
        bool backward = false;
        if (delta_ticks > 0x80000000u) {
          // Backward or out-of-order timestamp: do not advance the timeline
          // and keep the last accepted timestamp so the next frame's delta is
          // measured from the same anchor instead of being double-counted.
          delta_ticks = 0;
          backward = true;
          ++ts_backward_count_;
          if (ts_backward_count_ <= 5 || (ts_backward_count_ % 100 == 0)) {
            log_backward = true;
            backward_count = ts_backward_count_;
          }
        } else if (delta_ticks > 90000u) {
          // Cap a very large gap at one second instead of jumping the clock.
          delta_ticks = 90000u;
          ++ts_large_gap_count_;
          if (ts_large_gap_count_ <= 5 || (ts_large_gap_count_ % 100 == 0)) {
            log_large_gap = true;
            large_gap_count = ts_large_gap_count_;
          }
        }
        total_rtp_ticks_ += delta_ticks;
        if (!backward) {
          last_rtp_timestamp_ = rtp_timestamp;
        }
        ntp_time_ms = base_ntp_ms_ +
                      static_cast<int64_t>((total_rtp_ticks_ + 45u) / 90u);
        if (ntp_time_ms <= last_ntp_ms_) {
          ntp_time_ms = last_ntp_ms_ + 1;
          ++ts_clamp_1ms_count_;
          if (ts_clamp_1ms_count_ <= 5 || (ts_clamp_1ms_count_ % 100 == 0)) {
            log_clamp_1ms = true;
            clamp_count = ts_clamp_1ms_count_;
          }
        }
        last_ntp_ms_ = ntp_time_ms;
      }
      ntp_time_ms = last_ntp_ms_;
    }
    if (log_backward) {
      RTC_LOG(LS_INFO) << "RTCVideoSourceImpl backward RTP timestamp #"
                       << backward_count << " (prev=" << prev_rtp_ts
                       << " cur=" << rtp_timestamp
                       << " raw_delta=" << raw_delta_ticks << " seq=" << seq
                       << ")";
    } else if (log_large_gap) {
      RTC_LOG(LS_INFO) << "RTCVideoSourceImpl large RTP timestamp gap #"
                       << large_gap_count << " clamped to 90000 ticks (prev="
                       << prev_rtp_ts << " cur=" << rtp_timestamp
                       << " raw_delta=" << raw_delta_ticks << " seq=" << seq
                       << ")";
    }
    if (log_clamp_1ms) {
      RTC_LOG(LS_INFO) << "RTCVideoSourceImpl NTP timestamp clamped +1ms #"
                       << clamp_count << " (prev=" << prev_rtp_ts
                       << " cur=" << rtp_timestamp
                       << " raw_delta=" << raw_delta_ticks
                       << " ntp_ms=" << ntp_time_ms << " seq=" << seq << ")";
    }
  } else if (encoded_buffer) {
    std::lock_guard<std::mutex> lock(ntp_mutex_);
    encoded_buffer->set_source_sequence(++next_encoded_sequence_);
  }

  webrtc::VideoFrame::Builder builder =
      webrtc::VideoFrame::Builder()
          .set_video_frame_buffer(impl->buffer())
          .set_rotation(impl->rtc_rotation())
          .set_timestamp_us(timestamp_us);
  if (has_rtp_timestamp) {
    builder.set_rtp_timestamp(rtp_timestamp).set_ntp_time_ms(ntp_time_ms);
  }
  capturer_->OnFrame(builder.build());
}

void RTCVideoSourceImpl::AddProcessor(RTCVideoProcessor* processor) {
  if (processor && processing_capturer_) {
    processing_capturer_->AddProcessor(processor);
  }
}

void RTCVideoSourceImpl::RemoveProcessor(RTCVideoProcessor* processor) {
  if (processing_capturer_) {
    processing_capturer_->RemoveProcessor(processor);
  }
}

}  // namespace libwebrtc
