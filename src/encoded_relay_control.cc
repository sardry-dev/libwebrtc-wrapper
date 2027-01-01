#include "rtc_encoded_relay_control.h"

#include <atomic>

namespace libwebrtc {

namespace {

std::atomic<bool> g_encoded_relay_passthrough_enabled{false};

}  // namespace

void SetEncodedRelayPassthroughEnabled(bool enabled) {
  g_encoded_relay_passthrough_enabled.store(enabled, std::memory_order_release);
}

bool IsEncodedRelayPassthroughEnabled() {
  return g_encoded_relay_passthrough_enabled.load(std::memory_order_acquire);
}

}  // namespace libwebrtc
