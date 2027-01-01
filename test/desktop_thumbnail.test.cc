#include "src/rtc_desktop_media_list_impl.h"

#include <atomic>
#include <cstring>
#include <memory>
#include <thread>

#include "modules/desktop_capture/desktop_frame.h"
#include "test/gtest.h"

namespace {

std::unique_ptr<webrtc::DesktopFrame> MakeFrame(int width, int height) {
  auto frame = std::make_unique<webrtc::BasicDesktopFrame>(
      webrtc::DesktopSize(width, height));
  if (frame && frame->data() && width > 0 && height > 0) {
    for (int y = 0; y < height; ++y) {
      std::memset(frame->data() + y * frame->stride(), 0x80,
                  static_cast<size_t>(width) * webrtc::DesktopFrame::kBytesPerPixel);
    }
  }
  return frame;
}

TEST(DesktopThumbnailTest, RejectsInvalidCaptureAndHandlesConcurrentReads) {
  webrtc::DesktopCapturer::Source source;
  source.id = 1;
  source.title = "screen";
  libwebrtc::MediaSourceImpl media_source(nullptr, source, libwebrtc::kScreen);

  media_source.SaveCaptureResult(
      webrtc::DesktopCapturer::Result::ERROR_TEMPORARY, nullptr);
  EXPECT_EQ(media_source.thumbnail().size(), 0u);

  media_source.SaveCaptureResult(webrtc::DesktopCapturer::Result::SUCCESS,
                                 nullptr);
  EXPECT_EQ(media_source.thumbnail().size(), 0u);

  media_source.SaveCaptureResult(webrtc::DesktopCapturer::Result::SUCCESS,
                                 MakeFrame(0, 0));
  EXPECT_EQ(media_source.thumbnail().size(), 0u);

  media_source.SaveCaptureResult(webrtc::DesktopCapturer::Result::SUCCESS,
                                 MakeFrame(16, 16));
  const portable::vector<unsigned char> thumbnail = media_source.thumbnail();
  ASSERT_GE(thumbnail.size(), 2u);
  EXPECT_EQ(thumbnail[0], 0xFF);
  EXPECT_EQ(thumbnail[1], 0xD8);

  std::atomic<bool> stop{false};
  std::atomic<bool> bad_read{false};
  std::thread reader([&] {
    while (!stop.load()) {
      const portable::vector<unsigned char> current = media_source.thumbnail();
      if (current.size() < 2u || current[0] != 0xFF || current[1] != 0xD8) {
        bad_read.store(true);
      }
    }
  });

  for (int i = 0; i < 20; ++i) {
    auto frame = MakeFrame(16, 16);
    if (frame && frame->data()) {
      for (int y = 0; y < 16; ++y) {
        std::memset(frame->data() + y * frame->stride(),
                    static_cast<int>(0x40 + i), 16 * 4);
      }
    }
    media_source.SaveCaptureResult(webrtc::DesktopCapturer::Result::SUCCESS,
                                   std::move(frame));
  }
  stop.store(true);
  reader.join();
  EXPECT_FALSE(bad_read.load());
  EXPECT_GE(media_source.thumbnail().size(), 2u);
}

}  // namespace
