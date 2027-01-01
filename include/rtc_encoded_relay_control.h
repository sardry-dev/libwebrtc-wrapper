#ifndef LIB_WEBRTC_RTC_ENCODED_RELAY_CONTROL_HXX
#define LIB_WEBRTC_RTC_ENCODED_RELAY_CONTROL_HXX

#include "rtc_types.h"

namespace libwebrtc {

/**
 * @brief Enables or disables encoded-relay passthrough at runtime.
 *
 * When enabled, the H.264 video encoder factory advertises the passthrough
 * H.264 formats, restricts them to L1T1 and wraps H.264 encoders in
 * PassthroughVideoEncoder, and the Opus audio encoder factory wraps plain
 * 48 kHz mono/stereo Opus encoders in PassthroughAudioEncoder.
 *
 * When disabled (the default), both factories delegate unchanged, so ordinary
 * camera/screen H.264 and microphone Opus streams use WebRTC's built-in
 * encoders with no extra formats or scalability restrictions.
 *
 * This setting is process-global, thread-safe and atomic.
 *
 * @param enabled true to enable encoded-relay passthrough, false to disable.
 */
LIB_WEBRTC_API void SetEncodedRelayPassthroughEnabled(bool enabled);

/**
 * @brief Returns whether encoded-relay passthrough is currently enabled.
 *
 * Defaults to false.
 */
LIB_WEBRTC_API bool IsEncodedRelayPassthroughEnabled();

}  // namespace libwebrtc

#endif  // LIB_WEBRTC_RTC_ENCODED_RELAY_CONTROL_HXX
