// EEL2-backed runtime for Liveprog (.eel) DSP scripts.
#pragma once

#include <atomic>
#include <string>
#include <vector>

#include "dsp_program.h"

struct EelParam
{
  std::string name;               // variable name in the VM
  std::string label;              // display label
  double def = 0.0;
  double min = 0.0;
  double max = 1.0;
  double step = 0.0;              // 0 = continuous
  bool isEnum = false;            // {a,b,c} style dropdown
  std::vector<double> enumValues;
  double *var = nullptr;          // live VM variable, valid after compile()
};

struct EelSection
{
  std::string name;
  std::string code;
  int lineOffset = 0;
  void *handle = nullptr;
};

// Owns one NSEEL VM compiled from a Liveprog script.
class EelProgram : public DspProgram
{
public:
  EelProgram();
  ~EelProgram();
  EelProgram(const EelProgram &) = delete;
  EelProgram &operator=(const EelProgram &) = delete;

  bool compile(const std::string &source, std::string &error);
  void release();

  // DspProgram interface shared with native C++ processors.
  bool valid() const override { return m_valid; }
  void process(float *out, int frames) override;
  void setSampleRate(double sr) override;
  size_t parameterCount() const override { return params.size(); }
  bool parameterInfo(size_t index, DspParameterInfo &out) const override;
  double parameterValue(size_t index) const override;
  void setParameter(size_t index, double value) override;
  bool hasNonFinite() const override { return nonFinite; }
  void notifySliderChange()
  {
    m_sliderPending.store(true);
    // Scripts without @slider derive their coefficients in @init, so a control
    // move has to re-run @init for the change to be audible.
    if (m_initOnParamChange.load()) m_initPending.store(true);
  }
  bool hasSample() const { return m_sample.handle != nullptr; }
  bool hasBlock() const { return m_block.handle != nullptr; }

  const std::string &description() const { return m_desc; }
  const std::string &tags() const { return m_tags; }
  const std::string &error() const { return m_error; }

  std::vector<EelParam> params;

  // Peak meters, linear 0..1, reset by readMeters().
  float peakL = 0.0f, peakR = 0.0f;
  bool nonFinite = false;

private:
  static void splitSections(const std::string &src,
                            std::vector<EelSection> &sections,
                            std::string &header);
  static void parseHeader(const std::string &header,
                          std::string &desc, std::string &tags,
                          std::vector<EelParam> &params);

  void *m_vm = nullptr;
  void *m_gram = nullptr;
  bool m_valid = false;
  std::atomic<bool> m_sliderPending{true};
  std::atomic<bool> m_initPending{false};
  std::atomic<bool> m_initOnParamChange{false};
  double m_sampleRate = 48000.0;
  std::string m_desc, m_tags, m_error;
  EelSection m_init, m_slider, m_block, m_sample;
  double *m_srate = nullptr;
  double *m_spl0 = nullptr;
  double *m_spl1 = nullptr;
  double *m_blockSize = nullptr;
  double *m_numCh = nullptr;
};
