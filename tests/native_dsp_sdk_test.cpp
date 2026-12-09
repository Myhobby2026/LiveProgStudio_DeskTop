#include "lp_dsp_api.h"

#include <cmath>
#include <iostream>
#include <string>

class TestGainDsp
{
public:
  static std::size_t parameterCount() { return 1; }
  static LpDspParameterInfo parameterInfo(std::size_t index)
  {
    static const LpDspParameterInfo params[] = {
        LP_DSP_PARAMETER(gain, "Gain", 0.5f, 0.0f, 1.0f, 0.01f)};
    return params[index];
  }
  void prepare(double sr) { lastPreparedRate = sr; }
  static double lastPreparedRate;
  void setParameter(std::size_t index, float value) { if (index == 0) gain = value; }
  void process(float *io, int frames, double) {
    for (int i = 0; i < frames * 2; ++i) io[i] *= gain;
  }
private:
  float gain = 0.5f;
};
double TestGainDsp::lastPreparedRate = 0.0;
LP_DSP_EXPORT(TestGainDsp)

int main()
{
  const LpDspApi *api = lp_get_dsp_api();
  if (!api || api->abiVersion != LP_DSP_ABI_VERSION || api->parameterCount() != 1) return 1;
  LpDspParameterInfo info{};
  if (!api->parameterInfo(0, &info) || std::string(info.label) != "Gain") return 2;
  void *instance = api->create(48000.0);
  if (!instance) return 3;
  api->setParameter(instance, 0, 0.25f);
  api->setSampleRate(instance, 96000.0);
  if (std::fabs(TestGainDsp::lastPreparedRate - 96000.0) > 1e-9) return 5;
  float stereo[] = {1.0f, -1.0f, 0.5f, -0.5f};
  api->process(instance, stereo, 2, 48000.0);
  api->destroy(instance);
  if (std::fabs(stereo[0] - 0.25f) > 1e-6f || std::fabs(stereo[3] + 0.125f) > 1e-6f) return 4;
  std::cout << "native C++ DSP SDK test passed\n";
  return 0;
}
