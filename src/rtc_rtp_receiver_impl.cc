#include "rtc_rtp_receiver_impl.h"

#include "api/make_ref_counted.h"
#include "base/refcountedobject.h"
#include "rtc_audio_track_impl.h"
#include "rtc_dtls_transport_impl.h"
#include "rtc_media_stream_impl.h"
#include "rtc_rtp_parameters_impl.h"
#include "rtc_video_track_impl.h"

namespace libwebrtc {

RTCRtpReceiverImpl::RTCRtpReceiverImpl(
    webrtc::scoped_refptr<webrtc::RtpReceiverInterface> rtp_receiver)
    : rtp_receiver_(rtp_receiver), observer_(nullptr) {}

webrtc::scoped_refptr<webrtc::RtpReceiverInterface>
RTCRtpReceiverImpl::rtp_receiver() {
  return rtp_receiver_;
}

void RTCRtpReceiverImpl::OnFirstPacketReceived(webrtc::MediaType media_type) {
  if (nullptr != observer_) {
    observer_->OnFirstPacketReceived(static_cast<RTCMediaType>(media_type));
  }
}

scoped_refptr<RTCMediaTrack> RTCRtpReceiverImpl::track() const {
  webrtc::scoped_refptr<webrtc::MediaStreamTrackInterface> track =
      rtp_receiver_->track();
  if (nullptr == track.get()) {
    return scoped_refptr<RTCMediaTrack>();
  }
  if (track->kind() == webrtc::MediaStreamTrackInterface::kVideoKind) {
    return scoped_refptr<RTCMediaTrack>(new RefCountedObject<VideoTrackImpl>(
        webrtc::scoped_refptr<webrtc::VideoTrackInterface>(
            static_cast<webrtc::VideoTrackInterface*>(track.get()))));
  } else if (track->kind() == webrtc::MediaStreamTrackInterface::kAudioKind) {
    return scoped_refptr<RTCMediaTrack>(new RefCountedObject<AudioTrackImpl>(
        webrtc::scoped_refptr<webrtc::AudioTrackInterface>(
            static_cast<webrtc::AudioTrackInterface*>(track.get()))));
  }
  return scoped_refptr<RTCMediaTrack>();
}
scoped_refptr<RTCDtlsTransport> RTCRtpReceiverImpl::dtls_transport() const {
  if (nullptr == rtp_receiver_->dtls_transport().get()) {
    return scoped_refptr<RTCDtlsTransport>();
  }

  return new RefCountedObject<RTCDtlsTransportImpl>(
      rtp_receiver_->dtls_transport());
}

const vector<string> RTCRtpReceiverImpl::stream_ids() const {
  std::vector<string> vec;
  for (auto item : rtp_receiver_->stream_ids()) {
    vec.push_back(item);
  }
  return vec;
}

vector<scoped_refptr<RTCMediaStream>> RTCRtpReceiverImpl::streams() const {
  std::vector<scoped_refptr<RTCMediaStream>> streams;
  for (auto item : rtp_receiver_->streams()) {
    streams.push_back(new RefCountedObject<MediaStreamImpl>(item));
  }
  return streams;
}

RTCMediaType RTCRtpReceiverImpl::media_type() const {
  return static_cast<RTCMediaType>(rtp_receiver_->media_type());
}

const string RTCRtpReceiverImpl::id() const { return rtp_receiver_->id(); }
scoped_refptr<RTCRtpParameters> RTCRtpReceiverImpl::parameters() const {
  return new RefCountedObject<RTCRtpParametersImpl>(
      rtp_receiver_->GetParameters());
}
bool RTCRtpReceiverImpl::set_parameters(
    scoped_refptr<RTCRtpParameters> parameters) {
  return rtp_receiver_->SetParameters(
      static_cast<RTCRtpParametersImpl*>(parameters.get())->rtp_parameters());
}
void RTCRtpReceiverImpl::SetObserver(RTCRtpReceiverObserver* observer) {
  observer_ = observer;
  if (nullptr == observer) {
    rtp_receiver_->SetObserver(nullptr);
  } else {
    rtp_receiver_->SetObserver(this);
  }
}

void RTCRtpReceiverImpl::SetJitterBufferMinimumDelay(double delay_seconds) {
  rtp_receiver_->SetJitterBufferMinimumDelay(delay_seconds);
}

void RTCRtpReceiverImpl::SetEncodedVideoFrameObserver(
    RTCEncodedVideoFrameObserver* observer) {
  if (!encoded_frame_transformer_.get()) {
    if (observer == nullptr) {
      return;
    }
    encoded_frame_transformer_ =
        webrtc::make_ref_counted<EncodedFrameTransformer>();
    // A preview flag set before any observer was attached takes effect here.
    encoded_frame_transformer_->SetDecodeVideoFrames(decode_video_frames_);
  }
  encoded_frame_transformer_->SetVideoObserver(observer);
  // WebRTC's SetFrameTransformer cannot uninstall a transformer: passing
  // nullptr makes video and audio receivers construct a delegate around it and
  // crash in Init(). Keep it installed and let EncodedFrameTransformer forward
  // frames to the decoder while no observer is set.
  if (encoded_frame_transformer_->HasObserver()) {
    rtp_receiver_->SetFrameTransformer(encoded_frame_transformer_);
  }
}

void RTCRtpReceiverImpl::SetEncodedAudioFrameObserver(
    RTCEncodedAudioFrameObserver* observer) {
  if (!encoded_frame_transformer_.get()) {
    if (observer == nullptr) {
      return;
    }
    encoded_frame_transformer_ =
        webrtc::make_ref_counted<EncodedFrameTransformer>();
    // A preview flag set before any observer was attached takes effect here.
    encoded_frame_transformer_->SetDecodeVideoFrames(decode_video_frames_);
  }
  encoded_frame_transformer_->SetAudioObserver(observer);
  if (encoded_frame_transformer_->HasObserver()) {
    rtp_receiver_->SetFrameTransformer(encoded_frame_transformer_);
  }
}

void RTCRtpReceiverImpl::RequestKeyFrame() {
  webrtc::scoped_refptr<webrtc::MediaStreamTrackInterface> track =
      rtp_receiver_->track();
  if (!track.get() ||
      track->kind() != webrtc::MediaStreamTrackInterface::kVideoKind) {
    return;
  }
  auto* video_track = static_cast<webrtc::VideoTrackInterface*>(track.get());
  if (video_track->GetSource() != nullptr) {
    video_track->GetSource()->GenerateKeyFrame();
  }
}

void RTCRtpReceiverImpl::SetEncodedVideoFrameDecodingEnabled(bool enabled) {
  // Called from the platform thread. Transform() reads the transformer's copy
  // from the network thread, protected by the transformer's mutex.
  decode_video_frames_ = enabled;
  if (encoded_frame_transformer_.get()) {
    encoded_frame_transformer_->SetDecodeVideoFrames(enabled);
  }
}

}  // namespace libwebrtc
