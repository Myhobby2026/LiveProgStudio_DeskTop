// Headless verification: compiles every .eel in a folder and renders 0.5 s of audio.
#include <cmath>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "eel_engine.h"

namespace fs = std::filesystem;

static int run(const std::string &dir)
{
  std::fprintf(stderr, "probe: scanning '%s'\n", dir.c_str());
  std::fflush(stderr);

  std::vector<fs::path> files;
  for (auto &e : fs::directory_iterator(dir))
    if (e.is_regular_file() && e.path().extension() == ".eel") files.push_back(e.path());
  if (files.empty())
  {
    std::fprintf(stderr, "no .eel files in '%s'\n", dir.c_str());
    return 2;
  }
  std::sort(files.begin(), files.end());

  const double sr = 48000.0;
  const double pi = 3.14159265358979323846;
  int ok = 0, failed = 0;
  for (auto &p : files)
  {
    std::fprintf(stderr, "  %-44s ", p.filename().string().c_str());
    std::fflush(stderr);

    std::ifstream in(p, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();

    EelProgram prog;
    prog.setSampleRate(sr);
    std::string err;
    if (!prog.compile(ss.str(), err))
    {
      std::fprintf(stderr, "FAIL  %s\n", err.c_str());
      ++failed;
      continue;
    }

    const int frames = 512;
    const int total = static_cast<int>(sr * 0.5) / frames;
    std::vector<float> buf(frames * 2);
    double sumSq = 0.0;
    for (int b = 0; b < total; ++b)
    {
      for (int i = 0; i < frames; ++i)
      {
        const double t = (b * frames + i) / sr;
        const float s = static_cast<float>(0.25 * std::sin(2.0 * pi * 440.0 * t));
        buf[i * 2] = s;
        buf[i * 2 + 1] = s;
      }
      prog.process(buf.data(), frames);
      for (int i = 0; i < frames; ++i) sumSq += buf[i * 2] * buf[i * 2] + buf[i * 2 + 1] * buf[i * 2 + 1];
    }
    const double rms = std::sqrt(sumSq / (total * frames * 2));
    std::fprintf(stderr, "ok  rms=%.4f params=%2zu%s\n", rms, prog.params.size(),
                 prog.nonFinite ? "  NONFINITE!" : "");
    if (prog.nonFinite) ++failed;
    else ++ok;
  }
  std::fprintf(stderr, "\n%d ok, %d failed, %zu scripts\n", ok, failed, files.size());
  return failed ? 1 : 0;
}

int main(int argc, char **argv)
{
  try
  {
    return run(argc > 1 ? argv[1] : "scripts");
  }
  catch (const std::exception &e)
  {
    std::fprintf(stderr, "exception: %s\n", e.what());
    return 3;
  }
}
