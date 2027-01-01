# Encoded relay libwebrtc fork

This branch of `libwebrtc-wrapper` carries the wrapper changes used by the
flutter-webrtc encoded relay PoC for OBS WHIP input on Linux x64. The changes
used to live as patches in the flutter-webrtc repository; they are now
committed directly to the wrapper sources on this branch.

The fork publishes a Linux x64 libwebrtc archive from this repository's GitHub
Releases. flutter-webrtc selects that archive through
`third_party/libwebrtc_version.ini`; the wrapper sources are not rebuilt by the
plugin.

Only Linux x64 is built, and only H.264 video and Opus audio passthrough are
supported. AV1 is not advertised or accepted: `RTCEncodedVideoCodec::kAV1` is
kept only for source compatibility with existing callers.

## Wrapper changes

- `include/rtc_rtp_receiver.h` and `src/rtc_rtp_receiver_impl.*`: expose
  encoded video and audio frames from an `RTCRtpReceiver` without decoding
  them. With no observer set the receiver still forwards frames to its
  decoder, because WebRTC's `SetFrameTransformer` does not accept nullptr.
  Only H.264 video and Opus audio frames are delivered to the observers.
  `SetEncodedVideoFrameDecodingEnabled(true)` additionally hands every video
  frame to the receiver's own decoder after the observer has seen it, so a
  relay-backed receiver can still render its media track (off by default,
  costs CPU per frame, and never changes what the observer receives). Observer
  callbacks must not detach themselves synchronously; detaching waits for an
  in-flight callback to finish.
- `include/rtc_video_frame.h` and `src/rtc_video_frame_impl.*`: add
  `RTCVideoFrame::CreateEncoded` for H.264 Annex B access units and keep
  encoded frames out of the video adapter. A frame can carry a ref-counted
  `RTCKeyFrameRequestSink` so the encoder can ask the relay for a key frame;
  the sink is an interface because plugin and library use different standard
  libraries. The sender's RTP timestamp travels on the frame, and the custom
  video source derives a strictly increasing `ntp_time_ms` from it so frames
  arriving in the same millisecond are not dropped by `VideoStreamEncoder`.
- `src/passthrough_video_encoder.*`: add the switching H.264 passthrough
  encoder and factory wrapper. The factory adds the passthrough H.264 formats
  to both `GetSupportedFormats()` and `GetImplementations()`: the SDP offer
  reads the former, while the sender picks its codec from the latter in
  `SelectSendVideoCodecs()`. `QueryCodecSupport()` reports only L1T1 for the
  passthrough H.264 format, so `FallbackToDefaultScalabilityModeIfNotSupported()`
  rewrites a publisher's higher SVC mode to L1T1 before `InitEncode()`.
  Delta frames are held until a key frame only when the input timeline proves
  a hole: a gap in the sender's `source_sequence` (assigned by the custom video
  source), an NTP jump over 500 ms, or a failed `OnEncodedImage` call. A
  `frame_types` KEY request (viewer PLI/FIR or `setParameters`) is only logged
  and never arms the wait: the WHIP receiver may ignore such requests, and
  freezing on every one keeps a self-sustaining stall cascade going. When the
  wait starts, the encoder asks the sender for a key frame once through the
  ref-counted sink that the frame carries.
- `include/rtc_passthrough_audio.h` and `src/passthrough_audio_encoder.*`:
  add the Opus passthrough encoder and factory wrapper. Relayed Opus packets
  travel through the local audio source as PCM carriers, so they are never
  decoded and re-encoded.
- `include/rtc_encoded_relay_control.h` and `src/encoded_relay_control.cc`:
  add the process-global, thread-safe
  `SetEncodedRelayPassthroughEnabled(bool)` /
  `IsEncodedRelayPassthroughEnabled()` switch, default off. When disabled,
  both passthrough factories delegate unchanged to the built-in encoders (no
  extra H.264 formats, no L1T1 restriction, no passthrough wrappers), so
  normal camera/screen H.264 and microphone Opus streams are isolated from
  the relay path. When enabled, the H.264/Opus passthrough behavior above
  applies.
- `src/rtc_desktop_media_list_impl.*`: make `MediaSourceImpl::thumbnail_` safe
  against concurrent access. The X11 thumbnail worker, the capturer's
  `worker_thread_` and the signaling thread touched it without a lock while
  the screen-share picker requested thumbnails, corrupting the heap (a
  use-after-free). `thumbnail_` now sits behind a `webrtc::Mutex`, and
  `SaveCaptureResult()` rejects null frames, non-positive sizes and short
  strides, recreates the I420 buffer per dimension instead of by pixel count,
  and converts with `libyuv::ARGBToI420` on Linux.

## Build layout

- `VERSIONS`: pinned WebRTC and webrtc-build commits, Linux GN arguments, the
  artifact release tag, and the wrapper base commit used by the API check.
- `patches/*.patch`: upstream WebRTC patches that this wrapper applies to the
  WebRTC tree (`custom_audio_source_m150`,
  `add_libwebrtc_build_target`, the Linux desktop-capture fix, and
  `09-vse-skip-cwnd-drop-encoded.patch`). The last patch makes
  `VideoStreamEncoder` skip congestion-window frame dropping for `kNative`
  video frame buffers (encoded passthrough frames), so the process-global
  `WebRTC-CongestionWindow/QueueSize:350,MinBitrate:30000000,DropFrame:false/`
  field trial is no longer required. Normal I420 camera and screen-share
  streams keep the existing congestion-window drop behavior.
- `scripts/build_linux.py`: builds and packages `libwebrtc.so` with GN/Ninja
  from the pinned webrtc-build scripts. It copies this checkout into the
  WebRTC tree with the upstream Linux wrapper patches listed in the script
  and uses the `gn_args` entries in `VERSIONS`. GN links against the sysroot
  shipped in the checkout, so the result keeps that glibc baseline instead
  of the build host's.
- `scripts/check_wrapper_api.py`: rejects standard library types in public
  headers changed relative to `wrapper_base_commit`.
- `build/libwebrtc_linux_build.sh`: legacy Linux build entry point. It applies
  the same Linux wrapper patch set, including
  `09-vse-skip-cwnd-drop-encoded.patch`.

## Releases

`.github/workflows/libwebrtc-build.yml` builds and publishes
`libwebrtc-linux-x64-release.zip` to the `artifact_tag` Release in this
repository. Pushing a feature branch only builds and uploads the workflow
artifact; publishing runs on `main` pushes and refuses to overwrite an
existing release asset for the same tag. Dispatch the workflow on `main` with
`republish=true` when a tag must be replaced. Every build is a full WebRTC
build, so bump `artifact_tag` whenever the artifacts should be republished.
The current tag is `m150.7871.09-p21` (bumped for the passthrough control API
and the `VideoStreamEncoder` congestion-window patch).

flutter-webrtc's `third_party/libwebrtc_version.ini` must use this repository's
release URL and pin `binary_version_linux` to the `artifact_tag`, with the
matching `sha256_linux` value.
