#pragma once

#include <cstdint>

// Which physical side button turns the page back/forward (MappedInputManager::PageBack/PageForward).
// Pure, host-tested in test/cp21_ux.
//
// CrossPoint 2.1.0 added "Orient Side Buttons" (sideButtonFollowOrientation): in a landscape
// reading orientation the two side buttons swap roles, so the button nearer the start of a line
// turns back. OrbitInk adopts it opt-in, as upstream, and for landscape only: upstream also swaps
// in inverted portrait unconditionally, which would change OrbitInk's existing default there, so
// portrait and inverted portrait keep today's mapping whatever the setting says.
namespace side_buttons {

// Mirrors GfxRenderer::Orientation's declared order.
enum class Orientation : uint8_t { Portrait = 0, LandscapeClockwise = 1, PortraitInverted = 2, LandscapeCounterClockwise = 3 };

// Mirrors CrossPointSettings::SIDE_BUTTON_LAYOUT.
enum class Layout : uint8_t { PrevNext = 0, NextPrev = 1, Disabled = 2 };

enum class Physical : uint8_t { None, Up, Down };

constexpr bool swapped(const Orientation orientation, const bool followOrientation) {
  return followOrientation &&
         (orientation == Orientation::LandscapeClockwise || orientation == Orientation::LandscapeCounterClockwise);
}

// The physical button for the page-back (forward = false) or page-forward (forward = true) role.
constexpr Physical pageButton(const Layout layout, const bool forward, const bool isSwapped) {
  if (layout != Layout::PrevNext && layout != Layout::NextPrev) return Physical::None;
  // PrevNext: Up = back, Down = forward. NextPrev: the other way round. A swap flips either.
  const bool upTurnsBack = (layout == Layout::PrevNext) != isSwapped;
  if (forward) return upTurnsBack ? Physical::Down : Physical::Up;
  return upTurnsBack ? Physical::Up : Physical::Down;
}

}  // namespace side_buttons
