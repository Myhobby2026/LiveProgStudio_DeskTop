// Runtime compiler and host for native C++ DSP plugins. Windows/MSVC only.
#pragma once

#include "dsp_program.h"

#include <atomic>
#include <memory>
#include <filesystem>
#include <string>
#include <vector>

struct LpDspApi;

class NativeDspProgram final : public DspProgram
{
public:
  ~NativeDspProgram() override;
  NativeDspProgram(const NativeDspProgram &) = delete;
  NativeDspProgram &operator=(const NativeDspProgram &) = delete;

  static std::shared_ptr<NativeDspProgram> buildAndLoad(const std::string &source,
                                                        const std::filesystem::path &sdkDirectory,
                                                        const std::filesystem::path &sourceDirectory,
                                                        double sampleRate,
                                                        std::string &error);

  bool valid() const override { return m_instance != nullptr && m_api != nullptr; }
  void process(float *interleavedStereo, int frames) override;
  void setSampleRate(double sampleRate) override;
  size_t parameterCount() const override { return m_parameters.size(); }
  bool parameterInfo(size_t index, DspParameterInfo &out) const override;
  double parameterValue(size_t index) const override;
  void setParameter(size_t index, double value) override;
  bool hasNonFinite() const override { return m_nonFinite.load(); }

private:
  NativeDspProgram() = default;
  bool load(const std::filesystem::path &dllPath, double sampleRate, std::string &error);

  void *m_library = nullptr;
  const LpDspApi *m_api = nullptr;
  void *m_instance = nullptr;
  double m_sampleRate = 48000.0;
  std::atomic<bool> m_nonFinite{false};
  struct Parameter
  {
    DspParameterInfo info;
    std::atomic<float> desired{0.0f};
    float applied = 0.0f; // only the audio thread accesses this member
  };
  std::vector<std::unique_ptr<Parameter>> m_parameters;
  std::filesystem::path m_buildDirectory;
};
