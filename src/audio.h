// Real-time audio preview device (miniaudio).
#pragma once

#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "eel_engine.h"
#include "dsp_program.h"

class AudioEngine
{
public:
  enum class Source { Sine, PinkNoise, Sweep, File, System };

  struct DeviceInfo
  {
    std::string name;
    bool isDefault = false;
  };

  // Enumerate playback (capture=false) or recording (capture=true) devices.
  static std::vector<DeviceInfo> listDevices(bool capture);

  bool start();
  void stop();
  bool running() const { return m_running; }
  double sampleRate() const { return m_sampleRate; }

  // Programs run in order: chain[0] -> chain[1] -> ... (signal chain).
  void setChain(std::vector<std::shared_ptr<DspProgram>> chain);
  void setPlaying(bool playing) { m_playing = playing; }
  bool playing() const { return m_playing; }

  void setSource(Source s);
  Source source() const { return m_source; }
  void setToneHz(float hz) { m_toneHz = hz; }
  float toneHz() const { return m_toneHz; }
  void setGainDb(float db) { m_gainDb = db; }
  float gainDb() const { return m_gainDb; }
  void setBypass(bool b) { m_bypass = b; }
  bool bypass() const { return m_bypass; }

  // Empty string selects the system default. Restarts the device when running.
  void setPlaybackDevice(const std::string &name);
  void setCaptureDevice(const std::string &name);
  const std::string &playbackDeviceName() const { return m_playbackName; }
  const std::string &captureDeviceName() const { return m_captureName; }
  const std::string &captureError() const { return m_captureError; }
  bool captureRunning() const { return m_capture != nullptr; }

  bool loadFile(const std::string &path, std::string &error);
  bool hasFile() const;
  const std::string &fileName() const { return m_fileName; }

  // Peak levels (linear) since the last read.
  void readPeaks(float &l, float &r);

  // Called on the audio threads by the miniaudio callbacks.
  void render(float *out, unsigned frames);
  void capture(const float *input, unsigned frames);

private:
  void renderSource(float *out, unsigned frames);
  void renderFile(float *out, unsigned frames);
  void renderCapture(float *out, unsigned frames);

  bool startCapture();
  void stopCapture();
  void resetCaptureLocked();

  void *m_context = nullptr;
  void *m_device = nullptr;
  void *m_capture = nullptr;
  bool m_running = false;
  double m_sampleRate = 48000.0;

  std::string m_playbackName;
  std::string m_captureName;
  std::string m_captureError;

  std::atomic<bool> m_playing{true};
  std::atomic<bool> m_bypass{false};
  std::atomic<float> m_gainDb{0.0f};
  std::atomic<float> m_toneHz{440.0f};
  std::atomic<Source> m_source{Source::Sine};
  std::atomic<float> m_peakL{0.0f};
  std::atomic<float> m_peakR{0.0f};

  std::mutex m_programMutex;
  std::vector<std::shared_ptr<DspProgram>> m_chain;

  std::mutex m_fileMutex;
  std::shared_ptr<std::vector<float>> m_fileData; // interleaved stereo
  size_t m_filePos = 0;
  std::string m_fileName;

  // Capture ring buffer (interleaved stereo, arbitrary device rate).
  std::mutex m_capMutex;
  std::vector<float> m_capData;
  size_t m_capCap = 0;
  size_t m_capRead = 0;
  size_t m_capCount = 0;
  double m_capFrac = 0.0;
  double m_capRatio = 1.0;

  double m_phase = 0.0;
  double m_sweepPhase = 0.0;
  float m_pink[7] = {0, 0, 0, 0, 0, 0, 0};
  unsigned m_rng = 0x12345678u;
};
