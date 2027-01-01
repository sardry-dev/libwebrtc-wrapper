#ifndef LIB_WEBRTC_PASSTHROUGH_AUDIO_HXX
#define LIB_WEBRTC_PASSTHROUGH_AUDIO_HXX

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace libwebrtc {
namespace passthrough_audio {

// WebRTC audio streams always hand 10 ms of 48 kHz PCM to the encoder. The
// relay uses each 10 ms block as a carrier: a small header followed by the
// bytes of an Opus packet from the receiving peer. PassthroughAudioEncoder
// recognizes the header and emits the packet unchanged.
constexpr size_t kCarrierSampleRateHz = 48000;
constexpr size_t kCarrierSamplesPer10Ms = kCarrierSampleRateHz / 100;
constexpr size_t kCarrierBytesPer10Ms = kCarrierSamplesPer10Ms * 2;

// magic "WRAP", version, sequence, index, total, length (u16), checksum,
// reserved.
constexpr size_t kHeaderSize = 12;
constexpr size_t kMaxPayloadSize = kCarrierBytesPer10Ms - kHeaderSize;
constexpr uint8_t kVersion = 1;

struct CarrierHeader {
  uint8_t sequence = 0;
  // Index of this carrier inside the packet, 0 based.
  uint8_t index = 0;
  // Number of 10 ms carriers the packet spans.
  uint8_t total = 0;
  // Payload bytes stored in this carrier.
  uint16_t length = 0;
};

// Number of carriers needed for `payload_size` bytes, or 0 when the packet is
// too large or empty.
inline uint8_t CarrierTotalFor(size_t payload_size) {
  if (payload_size == 0 || payload_size > kMaxPayloadSize * 6) {
    return 0;
  }
  return static_cast<uint8_t>((payload_size + kMaxPayloadSize - 1) /
                              kMaxPayloadSize);
}

// True when `bytes` starts with the carrier magic and version, even if the rest
// is invalid: tells a damaged carrier from ordinary PCM.
inline bool IsCarrier(const uint8_t* bytes, size_t size) {
  static constexpr uint8_t kMagic[4] = {'W', 'R', 'A', 'P'};
  return bytes != nullptr && size >= kHeaderSize &&
         std::memcmp(bytes, kMagic, sizeof(kMagic)) == 0 &&
         bytes[4] == kVersion;
}

// Returns true when `bytes` (10 ms of PCM at 48 kHz) starts with a valid
// carrier header.
inline bool ParseCarrier(const uint8_t* bytes,
                         size_t size,
                         CarrierHeader* header) {
  if (!IsCarrier(bytes, size) || header == nullptr) {
    return false;
  }
  header->sequence = bytes[5];
  header->index = bytes[6];
  header->total = bytes[7];
  header->length = static_cast<uint16_t>(bytes[8] | (bytes[9] << 8));
  const size_t length = header->length;
  if (header->total == 0 || header->index >= header->total ||
      length == 0 || length > kMaxPayloadSize ||
      kHeaderSize + length > size) {
    return false;
  }
  uint8_t checksum = 0;
  for (size_t i = 0; i < length; ++i) {
    checksum ^= bytes[kHeaderSize + i];
  }
  return checksum == bytes[10];
}

// Writes one carrier into `bytes` (10 ms of PCM at 48 kHz). Invalid input
// leaves silence behind, which the encoder treats as ordinary audio.
inline void WriteCarrier(uint8_t* bytes,
                         size_t size,
                         uint8_t sequence,
                         uint8_t index,
                         uint8_t total,
                         const uint8_t* payload,
                         size_t length) {
  static constexpr uint8_t kMagic[4] = {'W', 'R', 'A', 'P'};
  if (bytes == nullptr) {
    return;
  }
  std::memset(bytes, 0, size);
  if (payload == nullptr || length == 0 || length > kMaxPayloadSize ||
      total == 0 || index >= total || size < kHeaderSize + length) {
    return;
  }
  std::memcpy(bytes, kMagic, sizeof(kMagic));
  bytes[4] = kVersion;
  bytes[5] = sequence;
  bytes[6] = index;
  bytes[7] = total;
  bytes[8] = static_cast<uint8_t>(length & 0xFF);
  bytes[9] = static_cast<uint8_t>((length >> 8) & 0xFF);
  uint8_t checksum = 0;
  for (size_t i = 0; i < length; ++i) {
    checksum ^= payload[i];
  }
  bytes[10] = checksum;
  bytes[11] = 0;
  std::memcpy(bytes + kHeaderSize, payload, length);
}

}  // namespace passthrough_audio
}  // namespace libwebrtc

#endif  // LIB_WEBRTC_PASSTHROUGH_AUDIO_HXX
