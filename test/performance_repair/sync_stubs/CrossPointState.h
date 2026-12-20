#pragma once
#include "DeferredProgress.h"
struct HostState {
  // The book the reader has open (src/CrossPointState.h). The suite's book is the open one.
  std::string openEpubPath = "/book.epub";
  DeferredProgress deferredProgress;
  bool quickResumeSkipRenderEligible = true;
  std::string bookOrbitResetPath, bookOrbitResetDocument;
  uint64_t bookOrbitResetTimestamp = 0;
  bool bookOrbitResetAcknowledged = false;
  std::string bookOrbitResetOwner;
  bool saveWorks = true;
  bool saveToFile() { return saveWorks; }
};
inline HostState APP_STATE;
