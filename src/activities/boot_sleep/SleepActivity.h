#pragma once
#include "activities/Activity.h"
#include "util/SleepScreenPolicy.h"

class Bitmap;
class Epub;
class HalFile;
namespace sleep_frame {
class Reader;
class Writer;
struct Spec;
}  // namespace sleep_frame

class SleepActivity final : public Activity {
 public:
  explicit SleepActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const SleepScreenPolicy& policy)
      : Activity("Sleep", renderer, mappedInput), policy(policy) {}
  void onEnter() override;

 private:
  void renderDefaultSleepScreen() const;
  void renderCustomSleepScreen() const;
  void renderCoverSleepScreen() const;
  bool renderPanelCoverSleepScreen(const Epub& epub, bool cropped) const;
  // X3 EPUB cover: the frame cache, else the X3 cover kind (panel or Contrast) drawn from its BMP
  // and saved as a frame. False leaves the cover to the shared path below it (legacy fallback).
  bool renderX3EpubCover(Epub& epub, bool cropped) const;
  bool renderSleepFrame(sleep_frame::Reader& reader, const sleep_frame::Spec& spec, const std::string& framePath,
                        bool& shown) const;
  // `capture`: the X3 frame-cache miss saves each plane it draws (before any invert or refresh).
  void renderBitmapSleepScreen(const Bitmap& bitmap, bool preserveBackground = false,
                               sleep_frame::Writer* capture = nullptr) const;
  bool renderSleepOverlayFile(HalFile& file, const char* path) const;
  bool renderTransparentOverlayPng(const std::string& path) const;
  bool renderSleepOverlayPath(const std::string& path) const;
  bool renderTransparentCustomSleepScreen() const;
  void renderLastScreenSleepScreen() const;
  void renderBlankSleepScreen() const;

  const SleepScreenPolicy policy;
  unsigned long popupMs = 0;  // onEnter() to the "Entering sleep" popup on screen (sleep cover log)
};
