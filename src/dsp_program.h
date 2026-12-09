// Shared contract for realtime DSP processors hosted by LiveProg Studio.
#pragma once

#include <cstddef>
#include <string>
#include <vector>

struct DspParameterInfo
{
  std::string id;
  std::string label;
  double defaultValue = 0.0;
  double min = 0.0;
  double max = 1.0;
  double step = 0.0;
  bool isEnum = false;
  std::vector<double> enumValues;
};

class DspProgram
{
public:
  virtual ~DspProgram() = default;
  virtual bool valid() const = 0;
  virtual void process(float *interleavedStereo, int frames) = 0;
  virtual void setSampleRate(double sampleRate) = 0;
  virtual size_t parameterCount() const = 0;
  virtual bool parameterInfo(size_t index, DspParameterInfo &out) const = 0;
  virtual double parameterValue(size_t index) const = 0;
  virtual void setParameter(size_t index, double value) = 0;
  virtual bool hasNonFinite() const { return false; }
};
