# ImageOps

Image kernels from CrossPoint 2.1.0 (https://github.com/crosspoint-reader/crosspoint-reader, tag
2.1.0, commit 67cd59b8ee37008f0d766fd36ee4be4cebf0fb50, crosspoint-reader#4575 "accelerate image
rendering on ESP32-S3"), Copyright (c) 2025 CrossPoint Reader organization, MIT License. Copied
unchanged; this README is the only addition.

- `ImageOpsConfig.h`: the kernels compile only when `CROSSPOINT_ACCELERATED_IMAGES` is 1, which
  is the default on the ESP32-S3 (X4C) and 0 elsewhere (X3, simulator). On the S3 the vector
  paths use the PIE SIMD instructions (`src/arch/esp32s3/*.S`); unaligned spans are staged
  through aligned stack blocks and tails run the scalar loop, so results equal the scalar
  kernels byte for byte.
- Callers keep their own scalar code for builds without the kernels.
- Host tests: `test/image_ops/run_image_ops.py` (CTest `ImageOps`).
