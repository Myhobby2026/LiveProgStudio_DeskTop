// LiveProg Studio native C++ DSP plugin SDK (ABI v1).
// Include this header in a .cpp file and export your DSP class with LP_DSP_EXPORT.
// The class must provide:
//   static std::size_t parameterCount();
//   static LpDspParameterInfo parameterInfo(std::size_t);
//   void prepare(double sampleRate);
//   void setParameter(std::size_t index, float value);
//   void process(float *stereoInterleaved, int frames, double sampleRate);
#pragma once
#include <cstddef>
#include <cstdint>

#if defined(_WIN32)
  #define LP_DSP_EXPORT_SYMBOL __declspec(dllexport)
#else
  #define LP_DSP_EXPORT_SYMBOL __attribute__((visibility("default")))
#endif

static constexpr std::uint32_t LP_DSP_ABI_VERSION = 1;

struct LpDspParameterInfo
{
  const char *id;
  const char *label;
  float defaultValue;
  float minValue;
  float maxValue;
  float step;
};

struct LpDspApi
{
  std::uint32_t abiVersion;
  void *(*create)(double sampleRate);
  void (*destroy)(void *instance);
  std::size_t (*parameterCount)();
  bool (*parameterInfo)(std::size_t index, LpDspParameterInfo *out);
  void (*setParameter)(void *instance, std::size_t index, float value);
  void (*setSampleRate)(void *instance, double sampleRate);
  void (*process)(void *instance, float *stereoInterleaved, int frames, double sampleRate);
};

// The ABI uses plain C-compatible data and function pointers. The wrappers also
// prevent ordinary C++ exceptions from crossing the DLL boundary.
#define LP_DSP_EXPORT(DspClass)                                                        \
  namespace {                                                                          \
  void *lpDspCreate_##DspClass(double sr) {                                             \
    try { auto *dsp = new DspClass(); dsp->prepare(sr); return dsp; }                   \
    catch (...) { return nullptr; }                                                     \
  }                                                                                    \
  void lpDspDestroy_##DspClass(void *p) {                                               \
    try { delete static_cast<DspClass *>(p); } catch (...) {}                           \
  }                                                                                    \
  std::size_t lpDspParamCount_##DspClass() {                                            \
    try { return DspClass::parameterCount(); } catch (...) { return 0; }                \
  }                                                                                    \
  bool lpDspParamInfo_##DspClass(std::size_t i, LpDspParameterInfo *out) {              \
    try {                                                                              \
      if (!out || i >= DspClass::parameterCount()) return false;                       \
      *out = DspClass::parameterInfo(i);                                                \
      return true;                                                                     \
    } catch (...) { return false; }                                                    \
  }                                                                                    \
  void lpDspSetParam_##DspClass(void *p, std::size_t i, float v) {                     \
    try { if (p) static_cast<DspClass *>(p)->setParameter(i, v); } catch (...) {}       \
  }                                                                                    \
  void lpDspSampleRate_##DspClass(void *p, double sr) {                                \
    try { if (p) static_cast<DspClass *>(p)->prepare(sr); } catch (...) {}              \
  }                                                                                    \
  void lpDspProcess_##DspClass(void *p, float *io, int frames, double sr) {            \
    if (!p || !io || frames <= 0) return;                                               \
    try { static_cast<DspClass *>(p)->process(io, frames, sr); }                        \
    catch (...) { for (int i = 0; i < frames * 2; ++i) io[i] = 0.0f; }                  \
  }                                                                                    \
  }                                                                                    \
  extern "C" LP_DSP_EXPORT_SYMBOL const LpDspApi *lp_get_dsp_api() {                  \
    static const LpDspApi api = {LP_DSP_ABI_VERSION,                                   \
        &lpDspCreate_##DspClass, &lpDspDestroy_##DspClass,                              \
        &lpDspParamCount_##DspClass, &lpDspParamInfo_##DspClass,                       \
        &lpDspSetParam_##DspClass, &lpDspSampleRate_##DspClass, &lpDspProcess_##DspClass}; \
    return &api;                                                                       \
  }

// Declare metadata for one UI slider in parameterInfo().
#define LP_DSP_PARAMETER(ID, LABEL, DEFAULT_VALUE, MIN_VALUE, MAX_VALUE, STEP_VALUE) \
  {#ID, LABEL, DEFAULT_VALUE, MIN_VALUE, MAX_VALUE, STEP_VALUE}
