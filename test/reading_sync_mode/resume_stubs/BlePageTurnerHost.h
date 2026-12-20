#pragma once
namespace pageturner {
inline bool radioHeld = false;
inline bool holdsCpu() { return radioHeld; }
inline bool prepareForWifi() { return true; }
}  // namespace pageturner
