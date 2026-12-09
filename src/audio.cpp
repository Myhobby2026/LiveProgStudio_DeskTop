#include "audio.h"

#define MINIAUDIO_IMPLEMENTATION
#include "miniaudio.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace
{
constexpr double kPi = 3.14159265358979323846;
constexpr size_t kCaptureCapFrames = 8192; // hard limit of the capture ring
constexpr size_t kCaptureTargetFrames = 2048; // keep ~43 ms of input buffered

void deviceCallback(ma_device *device, void *output, const void * /*input*/, ma_uint32 frameCount)
{
  auto *self = static_cast<AudioEngine *>(device->pUserData);
  if (self) self->render(static_cast<float *>(output), frameCount);
}

void captureCallback(ma_device *device, void * /*output*/, const void *input, ma_uint32 frameCount)
{
  auto *self = static_cast<AudioEngine *>(device->pUserData);
  if (self) self->capture(static_cast<const float *>(input), frameCount);
}

ma_device_id *findDeviceId(ma_context *context, bool capture, const std::string &name, ma_device_id &out)
{
  if (name.empty() || !context) return nullptr;
  ma_device_info *playbackInfos = nullptr;
  ma_device_info *captureInfos = nullptr;
  ma_uint32 playbackCount = 0;
  ma_uint32 captureCount = 0;
  if (ma_context_get_devices(context, &playbackInfos, &playbackCount, &captureInfos, &captureCount) != MA_SUCCESS)
    return nullptr;
  ma_device_info *infos = capture ? captureInfos : playbackInfos;
  const ma_uint32 count = capture ? captureCount : playbackCount;
  for (ma_uint32 i = 0; i < count; ++i)
  {
    if (name == infos[i].name)
    {
      out = infos[i].id;
      return &out;
    }
  }
  return nullptr;
}
} // namespace

std::vector<AudioEngine::DeviceInfo> AudioEngine::listDevices(bool capture)
{
  std::vector<DeviceInfo> result;
  ma_context context;
  if (ma_context_init(nullptr, 0, nullptr, &context) != MA_SUCCESS) return result;

  ma_device_info *playbackInfos = nullptr;
  ma_device_info *captureInfos = nullptr;
  ma_uint32 playbackCount = 0;
  ma_uint32 captureCount = 0;
  if (ma_context_get_devices(&context, &playbackInfos, &playbackCount, &captureInfos, &captureCount) == MA_SUCCESS)
  {
    ma_device_info *infos = capture ? captureInfos : playbackInfos;
    const ma_uint32 count = capture ? captureCount : playbackCount;
    for (ma_uint32 i = 0; i < count; ++i)
      result.push_back({ infos[i].name, infos[i].isDefault == MA_TRUE });
  }
  ma_context_uninit(&context);
  return result;
}

bool AudioEngine::start()
{
  if (m_running) return true;

  auto *context = new ma_context();
  if (ma_context_init(nullptr, 0, nullptr, context) != MA_SUCCESS)
  {
    delete context;
    return false;
  }
  m_context = context;

  ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
  cfg.playback.format = ma_format_f32;
  cfg.playback.channels = 2;
  cfg.sampleRate = 0; // native device rate
  cfg.periodSizeInFrames = 512;
  cfg.dataCallback = deviceCallback;
  cfg.pUserData = this;

  ma_device_id id{};
  cfg.playback.pDeviceID = findDeviceId(context, false, m_playbackName, id);

  auto *device = new ma_device();
  if (ma_device_init(context, &cfg, device) != MA_SUCCESS)
  {
    delete device;
    ma_context_uninit(context);
    delete context;
    m_context = nullptr;
    return false;
  }
  m_sampleRate = static_cast<double>(device->sampleRate);
  m_device = device;

  {
    std::lock_guard<std::mutex> lock(m_programMutex);
    for (auto &program : m_chain)
      if (program) program->setSampleRate(m_sampleRate);
  }

  if (ma_device_start(device) != MA_SUCCESS)
  {
    ma_device_uninit(device);
    delete device;
    m_device = nullptr;
    ma_context_uninit(context);
    delete context;
    m_context = nullptr;
    return false;
  }
  m_running = true;

  if (m_source.load() == Source::System) startCapture();
  return true;
}

void AudioEngine::stop()
{
  stopCapture();
  if (m_device)
  {
    auto *device = static_cast<ma_device *>(m_device);
    ma_device_uninit(device);
    delete device;
    m_device = nullptr;
  }
  if (m_context)
  {
    auto *context = static_cast<ma_context *>(m_context);
    ma_context_uninit(context);
    delete context;
    m_context = nullptr;
  }
  m_running = false;
}

void AudioEngine::setSource(Source s)
{
  const Source previous = m_source.exchange(s);
  if (previous == s) return;
  if (s == Source::System)
  {
    if (m_running) startCapture();
  }
  else
  {
    stopCapture();
  }
}

void AudioEngine::setPlaybackDevice(const std::string &name)
{
  if (name == m_playbackName) return;
  const std::string previous = m_playbackName;
  m_playbackName = name;
  if (!m_running) return;

  stop();
  if (!start())
  {
    m_playbackName = previous;
    if (!start()) m_playbackName.clear();
  }
}

void AudioEngine::setCaptureDevice(const std::string &name)
{
  if (name == m_captureName) return;
  m_captureName = name;
  if (m_running && m_source.load() == Source::System) startCapture();
}

bool AudioEngine::startCapture()
{
  stopCapture();
  m_captureError.clear();
  m_capture = nullptr;
  if (!m_context) return false;

  ma_device_config cfg = ma_device_config_init(ma_device_type_capture);
  cfg.capture.format = ma_format_f32;
  cfg.capture.channels = 2;
  cfg.sampleRate = 0; // native device rate
  cfg.periodSizeInFrames = 512;
  cfg.dataCallback = captureCallback;
  cfg.pUserData = this;

  ma_device_id id{};
  cfg.capture.pDeviceID = findDeviceId(static_cast<ma_context *>(m_context), true, m_captureName, id);

  auto *device = new ma_device();
  if (ma_device_init(static_cast<ma_context *>(m_context), &cfg, device) != MA_SUCCESS)
  {
    delete device;
    m_captureError = m_captureName.empty() ? "No default recording device is available."
                                           : "Could not open input \"" + m_captureName + "\".";
    return false;
  }

  // Reset the ring and match the capture rate to the output rate.
  {
    std::lock_guard<std::mutex> lock(m_capMutex);
    if (m_capCap != kCaptureCapFrames)
    {
      m_capData.assign(kCaptureCapFrames * 2, 0.0f);
      m_capCap = kCaptureCapFrames;
    }
    resetCaptureLocked();
    const double captureRate = static_cast<double>(device->sampleRate);
    m_capRatio = (m_sampleRate > 0.0) ? captureRate / m_sampleRate : 1.0;
    if (!(m_capRatio > 0.0)) m_capRatio = 1.0;
  }

  if (ma_device_start(device) != MA_SUCCESS)
  {
    ma_device_uninit(device);
    delete device;
    m_captureError = "Could not start input stream.";
    return false;
  }
  m_capture = device;
  return true;
}

void AudioEngine::stopCapture()
{
  if (!m_capture) return;
  auto *device = static_cast<ma_device *>(m_capture);
  ma_device_uninit(device);
  delete device;
  m_capture = nullptr;
  std::lock_guard<std::mutex> lock(m_capMutex);
  resetCaptureLocked();
}

void AudioEngine::resetCaptureLocked()
{
  m_capRead = 0;
  m_capCount = 0;
  m_capFrac = 0.0;
  if (!m_capData.empty()) std::fill(m_capData.begin(), m_capData.end(), 0.0f);
}

void AudioEngine::capture(const float *input, unsigned frames)
{
  if (!input || frames == 0) return;
  std::lock_guard<std::mutex> lock(m_capMutex);
  if (m_capCap == 0) return;

  for (unsigned i = 0; i < frames; ++i)
  {
    if (m_capCount == m_capCap)
    {
      m_capRead = (m_capRead + 1) % m_capCap;
      --m_capCount;
    }
    const size_t w = (m_capRead + m_capCount) % m_capCap;
    m_capData[w * 2] = input[i * 2];
    m_capData[w * 2 + 1] = input[i * 2 + 1];
    ++m_capCount;
  }

  // Cap latency by dropping stale input.
  if (m_capCount > kCaptureTargetFrames)
  {
    const size_t drop = m_capCount - kCaptureTargetFrames;
    m_capRead = (m_capRead + drop) % m_capCap;
    m_capCount -= drop;
    m_capFrac = 0.0;
  }
}

void AudioEngine::renderCapture(float *out, unsigned frames)
{
  std::lock_guard<std::mutex> lock(m_capMutex);
  if (m_capCount < 2)
  {
    std::memset(out, 0, frames * 2 * sizeof(float));
    m_capFrac = 0.0;
    return;
  }

  for (unsigned i = 0; i < frames; ++i)
  {
    if (m_capCount < 2) // input ran dry: output silence for the rest of the block
    {
      out[i * 2] = 0.0f;
      out[i * 2 + 1] = 0.0f;
      m_capFrac = 0.0;
      continue;
    }
    const size_t i0 = m_capRead;
    const size_t i1 = (m_capRead + 1) % m_capCap;
    const float t = static_cast<float>(m_capFrac);
    out[i * 2] = m_capData[i0 * 2] + (m_capData[i1 * 2] - m_capData[i0 * 2]) * t;
    out[i * 2 + 1] = m_capData[i0 * 2 + 1] + (m_capData[i1 * 2 + 1] - m_capData[i0 * 2 + 1]) * t;

    m_capFrac += m_capRatio;
    while (m_capFrac >= 1.0 && m_capCount > 1)
    {
      m_capFrac -= 1.0;
      m_capRead = (m_capRead + 1) % m_capCap;
      --m_capCount;
    }
    if (m_capCount <= 1) m_capFrac = 0.0;
  }
}

void AudioEngine::setChain(std::vector<std::shared_ptr<EelProgram>> chain)
{
  std::lock_guard<std::mutex> lock(m_programMutex);
  m_chain.clear();
  m_chain.reserve(chain.size());
  for (auto &program : chain)
  {
    if (!program || !program->valid()) continue;
    program->setSampleRate(m_sampleRate);
    m_chain.push_back(std::move(program));
  }
}

bool AudioEngine::hasFile() const
{
  std::lock_guard<std::mutex> lock(const_cast<std::mutex &>(m_fileMutex));
  return m_fileData && !m_fileData->empty();
}

bool AudioEngine::loadFile(const std::string &path, std::string &error)
{
  ma_decoder_config cfg = ma_decoder_config_init(ma_format_f32, 2, static_cast<ma_uint32>(m_sampleRate));
  ma_decoder decoder;
  if (ma_decoder_init_file(path.c_str(), &cfg, &decoder) != MA_SUCCESS)
  {
    error = "could not decode " + path;
    return false;
  }

  auto data = std::make_shared<std::vector<float>>();
  ma_uint64 total = 0;
  if (ma_decoder_get_length_in_pcm_frames(&decoder, &total) == MA_SUCCESS && total > 0)
    data->reserve(static_cast<size_t>(total) * 2);

  float chunk[4096 * 2];
  for (;;)
  {
    ma_uint64 got = 0;
    if (ma_decoder_read_pcm_frames(&decoder, chunk, 4096, &got) != MA_SUCCESS || got == 0) break;
    data->insert(data->end(), chunk, chunk + got * 2);
  }
  ma_decoder_uninit(&decoder);

  if (data->empty())
  {
    error = "file contained no audio";
    return false;
  }

  {
    std::lock_guard<std::mutex> lock(m_fileMutex);
    m_fileData = std::move(data);
    m_filePos = 0;
  }
  const size_t slash = path.find_last_of("/\\");
  m_fileName = slash == std::string::npos ? path : path.substr(slash + 1);
  m_source = Source::File;
  return true;
}

void AudioEngine::readPeaks(float &l, float &r)
{
  l = m_peakL.exchange(0.0f);
  r = m_peakR.exchange(0.0f);
}

void AudioEngine::renderSource(float *out, unsigned frames)
{
  switch (m_source.load())
  {
  case Source::Sine:
  {
    const double inc = 2.0 * kPi * m_toneHz.load() / m_sampleRate;
    for (unsigned i = 0; i < frames; ++i)
    {
      const float s = static_cast<float>(0.25 * std::sin(m_phase));
      out[i * 2] = s;
      out[i * 2 + 1] = s;
      m_phase += inc;
      if (m_phase > 2.0 * kPi) m_phase -= 2.0 * kPi;
    }
    break;
  }
  case Source::PinkNoise:
  {
    for (unsigned i = 0; i < frames; ++i)
    {
      m_rng = m_rng * 1664525u + 1013904223u;
      const float white = (static_cast<float>(m_rng >> 8) / 8388608.0f) - 1.0f;
      m_pink[0] = 0.99886f * m_pink[0] + white * 0.0555179f;
      m_pink[1] = 0.99332f * m_pink[1] + white * 0.0750759f;
      m_pink[2] = 0.96900f * m_pink[2] + white * 0.1538520f;
      m_pink[3] = 0.86650f * m_pink[3] + white * 0.3104856f;
      m_pink[4] = 0.55000f * m_pink[4] + white * 0.5329522f;
      m_pink[5] = -0.7616f * m_pink[5] - white * 0.0168980f;
      const float pink = (m_pink[0] + m_pink[1] + m_pink[2] + m_pink[3] + m_pink[4] + m_pink[5] +
                          m_pink[6] + white * 0.5362f) * 0.05f;
      m_pink[6] = white * 0.115926f;
      out[i * 2] = pink;
      out[i * 2 + 1] = pink;
    }
    break;
  }
  case Source::Sweep:
  {
    const double duration = 6.0;
    for (unsigned i = 0; i < frames; ++i)
    {
      const double t = m_sweepPhase;
      const double f = 20.0 * std::pow(1000.0, t / duration); // 20 Hz -> 20 kHz
      const float s = static_cast<float>(0.22 * std::sin(2.0 * kPi * f * t));
      out[i * 2] = s;
      out[i * 2 + 1] = s;
      m_sweepPhase += 1.0 / m_sampleRate;
      if (m_sweepPhase >= duration) m_sweepPhase = 0.0;
    }
    break;
  }
  case Source::File:
    renderFile(out, frames);
    break;
  case Source::System:
    renderCapture(out, frames);
    break;
  }
}

void AudioEngine::renderFile(float *out, unsigned frames)
{
  std::shared_ptr<std::vector<float>> data;
  {
    std::lock_guard<std::mutex> lock(m_fileMutex);
    data = m_fileData;
  }
  if (!data || data->empty())
  {
    std::memset(out, 0, frames * 2 * sizeof(float));
    return;
  }
  const size_t totalFrames = data->size() / 2;
  for (unsigned i = 0; i < frames; ++i)
  {
    if (m_filePos >= totalFrames) m_filePos = 0;
    out[i * 2] = (*data)[m_filePos * 2];
    out[i * 2 + 1] = (*data)[m_filePos * 2 + 1];
    ++m_filePos;
  }
}

void AudioEngine::render(float *out, unsigned frames)
{
  if (!m_playing.load())
  {
    std::memset(out, 0, frames * 2 * sizeof(float));
    m_peakL.store(0.0f);
    m_peakR.store(0.0f);
    return;
  }

  renderSource(out, frames);

  if (!m_bypass.load())
  {
    std::lock_guard<std::mutex> lock(m_programMutex);
    // Signal chain: each enabled tab processes the output of the previous one.
    for (auto &program : m_chain)
      if (program && program->valid()) program->process(out, static_cast<int>(frames));
  }

  const float gain = std::pow(10.0f, m_gainDb.load() / 20.0f);
  float peakL = 0.0f, peakR = 0.0f;
  for (unsigned i = 0; i < frames; ++i)
  {
    out[i * 2] *= gain;
    out[i * 2 + 1] *= gain;
    peakL = std::fmax(peakL, std::fabs(out[i * 2]));
    peakR = std::fmax(peakR, std::fabs(out[i * 2 + 1]));
  }

  const float prevL = m_peakL.load();
  const float prevR = m_peakR.load();
  m_peakL.store(std::fmax(prevL, peakL));
  m_peakR.store(std::fmax(prevR, peakR));
}
