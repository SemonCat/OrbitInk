#pragma once

#include "activities/Activity.h"
#include "util/ZhTwHqFontInstaller.h"

// Downloads, verifies and installs this board's zh-TW high-quality font, then applies it when the
// reader font is still the zh-TW profile's managed default (docs/zh-tw-hq-font.md).
//
// Mode::Auto is started once by Home on the first boot to Home after an install or upgrade: with a
// saved network it connects and downloads on its own. Without one it asks first (Confirm connects,
// Back skips; it never scans uninvited). A package above ZhTwHqFont::AUTO_ASK_ABOVE_BYTES (the X4C
// KaiPixel) shows the same offer with its size; with a saved network and the battery allowing, it
// says it starts by itself and connects after ZhTwHqFont::AUTO_START_DELAY_MS unless Back is
// pressed. Mode::Manual is the Settings entry, always available: it is also the retry. Both
// reuse what an earlier run left on the card, and neither connects when the card lacks the space.
//
// Back is read while files are hashed and while data arrives. During a TLS connect or a stalled
// transfer (up to the 20 s ota_fetch idle timeout) it is seen only once data flows again or the
// request ends, so a held Back stops the run there; a short press in that window can be missed.
//
// Leaving the screen with Wi-Fi up, or after the font changed, restarts silently to Home: that frees
// the TLS heap and loads the new font through the normal boot path (SdCardFontSystem::begin).
//
// Kind::Base installs the basic Chinese font (ZhTwBaseFont::PACKAGE, about 1 MB) of a UI-subset
// image instead: the same checks, staging and resume, its own texts (with the offline copy path),
// and no reader font change (the restart attaches it). Mode::Prompt is the reader's notice when a
// book opens without it: the offer is always shown first and never starts by itself; Back returns
// to the caller, which opens the book with the built-in font.
class ZhTwHqFontActivity final : public Activity {
 public:
  enum class Mode : uint8_t { Auto, Manual, Prompt };
  enum class Kind : uint8_t { Hq, Base };

  ZhTwHqFontActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const ZhTwHqFont::Package& package,
                     Mode mode, Kind kind = Kind::Hq)
      : Activity("ZhTwHqFont", renderer, mappedInput), installer_(package), mode_(mode), kind_(kind) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override { return busy(); }
  bool skipLoopDelay() override { return busy(); }

 private:
  enum class State : uint8_t { Checking, Offer, Wifi, Downloading, Done, Failed };

  zh_tw_hq_font::Installer installer_;
  const Mode mode_;
  const Kind kind_;
  volatile State state_ = State::Checking;
  volatile bool cancel_ = false;
  zh_tw_hq_font::Result failure_ = zh_tw_hq_font::Result::OK;
  bool applied_ = false;       // the reader font changed to the HQ family
  bool needRestart_ = false;   // files moved into the family folder or settings changed
  bool wifiStarted_ = false;
  bool workPending_ = false;   // loop() runs the next blocking step
  bool offerStartsByItself_ = false;  // the offer connects after AUTO_START_DELAY_MS unless Back
  unsigned long offerShownAt_ = 0;
  int lastPaintKey_ = -1;

  // Leaves the screen once no key is held (see loop()); every way out goes through it.
  void close();
  bool buttonHeld() const;
  bool closing_ = false;
  bool closed_ = false;
  bool busy() const { return state_ == State::Checking || state_ == State::Downloading; }
  void setState(State s);
  void runCheck();
  void startNetwork();
  void onWifiResult(bool connected);
  void runDownload();
  void finishInstall();
  void fail(zh_tw_hq_font::Result r);
  zh_tw_hq_font::Installer::Hooks hooks();
  static void onProgress(void* ctx);
  static void beforeNetwork(void* ctx);
};
