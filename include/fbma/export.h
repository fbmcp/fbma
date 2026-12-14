// Author: Ioannis Brant-Ioannidis

// Symbol export control for the static and the shared library.

#ifndef FBMA_INCLUDE_FBMA_EXPORT_H_
#define FBMA_INCLUDE_FBMA_EXPORT_H_

#if defined(_WIN32)
#if defined(FBMA_BUILDING_LIBRARY)
#define FBMA_API __declspec(dllexport)
#elif defined(FBMA_SHARED)
#define FBMA_API __declspec(dllimport)
#else
#define FBMA_API
#endif
#else
#define FBMA_API __attribute__((visibility("default")))
#endif

#endif  // FBMA_INCLUDE_FBMA_EXPORT_H_
