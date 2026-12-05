#pragma once

#include <HalStorage.h>

// Inspects a downloaded cover before any decoder runs. Accepts noninterlaced 8-bit PNG and
// 8-bit baseline JPEG; `allowProgressive` also accepts 8-bit progressive JPEG (X3 only: stock
// BookOrbit thumbnails are progressive, and JPEGDEC decodes those at 1/8 scale from the DC scan,
// so the converter's buffers shrink rather than grow; a progressive file must end in EOI).
// Source dimensions are at most 512 x 768 either way. Rewinds `file` to 0 on success.
bool bookOrbitCoverImageSupported(HalFile& file, bool& png, bool allowProgressive);
