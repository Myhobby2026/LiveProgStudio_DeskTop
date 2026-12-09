#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#include "native_dsp.h"
#include "lp_dsp_api.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;
namespace
{
std::atomic<unsigned long long> g_buildId{1};

std::wstring quote(const fs::path &p)
{
  return L"\"" + p.wstring() + L"\"";
}

fs::path vswherePath()
{
  wchar_t pf[32768] = {};
  DWORD n = GetEnvironmentVariableW(L"ProgramFiles(x86)", pf, 32768);
  if (!n || n >= 32768) n = GetEnvironmentVariableW(L"ProgramFiles", pf, 32768);
  if (!n || n >= 32768) return {};
  return fs::path(pf) / L"Microsoft Visual Studio" / L"Installer" / L"vswhere.exe";
}

fs::path findVcvars()
{
  // Prefer the installation selected by vswhere, so launching the app outside
  // a Developer Command Prompt still finds the user's MSVC environment.
  const fs::path vswhere = vswherePath();
  if (fs::exists(vswhere))
  {
    std::string command = "\"" + vswhere.string() +
        "\" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath";
    FILE *pipe = _popen(command.c_str(), "r");
    if (pipe)
    {
      char buffer[1024];
      std::string root;
      if (std::fgets(buffer, sizeof(buffer), pipe)) root = buffer;
      _pclose(pipe);
      while (!root.empty() && (root.back() == '\r' || root.back() == '\n')) root.pop_back();
      if (!root.empty())
      {
        fs::path candidate = fs::path(root) / L"VC" / L"Auxiliary" / L"Build" / L"vcvars64.bat";
        if (fs::exists(candidate)) return candidate;
      }
    }
  }

  // If started from a VS developer shell, VCToolsInstallDir is already set.
  wchar_t tools[32768] = {};
  DWORD n = GetEnvironmentVariableW(L"VCToolsInstallDir", tools, 32768);
  if (n && n < 32768)
  {
    fs::path p(tools);
    p = p.parent_path().parent_path().parent_path() / L"Auxiliary" / L"Build" / L"vcvars64.bat";
    if (fs::exists(p)) return p;
  }
  return {};
}

std::string toUtf8(const std::wstring &wide)
{
  if (wide.empty()) return {};
  const int bytes = WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, nullptr, 0, nullptr, nullptr);
  if (bytes <= 1) return {};
  std::string result(static_cast<size_t>(bytes), '\0');
  WideCharToMultiByte(CP_UTF8, 0, wide.c_str(), -1, result.data(), bytes, nullptr, nullptr);
  result.resize(static_cast<size_t>(bytes - 1));
  return result;
}

bool runBuild(const fs::path &vcvars, const fs::path &source, const fs::path &dll,
              const fs::path &sdk, const fs::path &sourceDirectory,
              const fs::path &batchFile, const fs::path &log, std::string &error)
{
  // Keep the batch file simple and capture the entire child process through
  // inherited standard handles. Per-command cmd redirections could fail or
  // truncate diagnostics when the log was briefly held by another process.
  std::string batch = "@echo off\r\nchcp 65001 >nul\r\ncall " + toUtf8(quote(vcvars)) +
      "\r\necho [LiveProgStudio] vcvars returned with errorlevel %errorlevel%\r\n"
      "if errorlevel 1 exit /b 101\r\nwhere.exe cl.exe\r\n"
      "if errorlevel 1 exit /b 102\r\ncl.exe /nologo /std:c++17 /EHsc /O2 /LD /MT /I" +
      toUtf8(quote(sdk)) + " /I" + toUtf8(quote(sourceDirectory)) + " " +
      toUtf8(quote(source)) + " /link /OUT:" + toUtf8(quote(dll)) +
      "\r\nexit /b %errorlevel%\r\n";
  {
    std::ofstream out(batchFile, std::ios::binary | std::ios::trunc);
    if (!out)
    {
      error = "Could not write MSVC build script: " + batchFile.string();
      return false;
    }
    out.write(batch.data(), static_cast<std::streamsize>(batch.size()));
  }

  SECURITY_ATTRIBUTES sa{};
  sa.nLength = sizeof(sa);
  sa.bInheritHandle = TRUE;
  HANDLE logHandle = CreateFileW(log.c_str(), GENERIC_WRITE,
      FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, CREATE_ALWAYS,
      FILE_ATTRIBUTE_NORMAL, nullptr);
  if (logHandle == INVALID_HANDLE_VALUE)
  {
    error = "Could not create MSVC build log (Windows error " +
            std::to_string(GetLastError()) + ")";
    return false;
  }
  HANDLE inputHandle = CreateFileW(L"NUL", GENERIC_READ,
      FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING,
      FILE_ATTRIBUTE_NORMAL, nullptr);
  if (inputHandle == INVALID_HANDLE_VALUE)
  {
    CloseHandle(logHandle);
    error = "Could not open NUL for the MSVC compiler process (Windows error " +
            std::to_string(GetLastError()) + ")";
    return false;
  }

  std::wstring commandLine = L"cmd.exe /d /c call " + quote(batchFile);
  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESHOWWINDOW | STARTF_USESTDHANDLES;
  si.wShowWindow = SW_HIDE;
  si.hStdInput = inputHandle;
  si.hStdOutput = logHandle;
  si.hStdError = logHandle;
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, TRUE,
                      CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
  {
    const DWORD createError = GetLastError();
    CloseHandle(inputHandle);
    CloseHandle(logHandle);
    error = "Could not start the MSVC compiler process (Windows error " +
            std::to_string(createError) + ")";
    return false;
  }
  CloseHandle(inputHandle);
  CloseHandle(logHandle);
  const DWORD wait = WaitForSingleObject(pi.hProcess, 120000);
  const bool timedOut = wait == WAIT_TIMEOUT;
  if (timedOut)
  {
    TerminateProcess(pi.hProcess, 1);
    WaitForSingleObject(pi.hProcess, 5000);
  }
  DWORD exitCode = 1;
  GetExitCodeProcess(pi.hProcess, &exitCode);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);

  std::ifstream in(log, std::ios::binary);
  std::ostringstream contents;
  contents << in.rdbuf();
  std::string output = contents.str();
  constexpr size_t kMaxDiagnosticBytes = 64 * 1024;
  if (output.size() > kMaxDiagnosticBytes)
    output = output.substr(output.size() - kMaxDiagnosticBytes);
  if (timedOut || wait != WAIT_OBJECT_0 || exitCode != 0 || !fs::exists(dll))
  {
    if (timedOut) error = "C++ build timed out after 120 seconds";
    else if (output.empty())
      error = "MSVC build failed with exit code " + std::to_string(exitCode) +
              ", but the compiler log was empty";
    else error = output;
    return false;
  }
  return true;
}
} // namespace

NativeDspProgram::~NativeDspProgram()
{
  if (m_api && m_instance) m_api->destroy(m_instance);
  m_instance = nullptr;
  m_api = nullptr;
  if (m_library) FreeLibrary(static_cast<HMODULE>(m_library));
  m_library = nullptr;
  if (!m_buildDirectory.empty())
  {
    std::error_code ec;
    fs::remove_all(m_buildDirectory, ec);
  }
}

std::shared_ptr<NativeDspProgram> NativeDspProgram::buildAndLoad(
    const std::string &source, const fs::path &sdkDirectory,
    const fs::path &sourceDirectory,
    double sampleRate, std::string &error)
{
  const fs::path vcvars = findVcvars();
  if (vcvars.empty())
  {
    error = "MSVC C++ tools were not found. Install Visual Studio/Build Tools with "
            "Desktop development with C++ (or launch from a VS developer prompt).";
    return nullptr;
  }

  std::error_code ec;
  fs::path temp = fs::temp_directory_path(ec);
  if (ec)
  {
    error = "Could not locate the Windows temporary folder";
    return nullptr;
  }
  const auto id = g_buildId.fetch_add(1);
  fs::path buildDir = temp / L"LiveProgStudio" / (L"cpp_" + std::to_wstring(id));
  fs::create_directories(buildDir, ec);
  if (ec)
  {
    error = "Could not create C++ build directory: " + ec.message();
    return nullptr;
  }

  const fs::path cpp = buildDir / L"NativeDspSource.cpp";
  const fs::path dll = buildDir / (L"LiveProgDsp_" + std::to_wstring(id) + L".dll");
  const fs::path log = buildDir / L"build.log";
  const fs::path batchFile = buildDir / L"build_cpp.cmd";
  {
    std::ofstream out(cpp, std::ios::binary | std::ios::trunc);
    if (!out)
    {
      error = "Could not write temporary C++ build source";
      fs::remove_all(buildDir, ec);
      return nullptr;
    }
    out.write(source.data(), static_cast<std::streamsize>(source.size()));
  }
  if (!runBuild(vcvars, cpp, dll, sdkDirectory, sourceDirectory, batchFile, log, error))
  {
    error += "\nBuild log retained at: " + log.string();
    return nullptr;
  }

  auto program = std::shared_ptr<NativeDspProgram>(new NativeDspProgram());
  program->m_buildDirectory = buildDir;
  if (!program->load(dll, sampleRate, error)) return nullptr;
  return program;
}

bool NativeDspProgram::load(const fs::path &dllPath, double sampleRate, std::string &error)
{
  m_library = LoadLibraryExW(dllPath.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (!m_library)
  {
    error = "Could not load compiled DSP DLL (Windows error " + std::to_string(GetLastError()) + ")";
    return false;
  }
  using GetApi = const LpDspApi *(*)();
  auto getApi = reinterpret_cast<GetApi>(GetProcAddress(static_cast<HMODULE>(m_library), "lp_get_dsp_api"));
  if (!getApi || !(m_api = getApi()) || m_api->abiVersion != LP_DSP_ABI_VERSION)
  {
    error = "Compiled DLL has no compatible LiveProg DSP entry point (ABI v1 required)";
    return false;
  }
  const std::size_t count = m_api->parameterCount();
  if (count > 256)
  {
    error = "Native DSP declares too many parameters (maximum is 256)";
    return false;
  }
  m_sampleRate = sampleRate;
  m_instance = m_api->create(sampleRate);
  if (!m_instance)
  {
    error = "Native DSP instance creation failed";
    return false;
  }
  for (std::size_t i = 0; i < count; ++i)
  {
    LpDspParameterInfo raw{};
    if (!m_api->parameterInfo(i, &raw) || !raw.id || !raw.label ||
        !std::isfinite(raw.defaultValue) || !std::isfinite(raw.minValue) ||
        !std::isfinite(raw.maxValue) || !std::isfinite(raw.step) ||
        raw.minValue > raw.maxValue || raw.defaultValue < raw.minValue ||
        raw.defaultValue > raw.maxValue || raw.step < 0.0f)
    {
      error = "Native DSP has invalid slider metadata at parameter " + std::to_string(i);
      return false;
    }
    auto p = std::make_unique<Parameter>();
    p->info.id = raw.id;
    p->info.label = raw.label;
    p->info.defaultValue = raw.defaultValue;
    p->info.min = raw.minValue;
    p->info.max = raw.maxValue;
    p->info.step = std::max(0.0f, raw.step);
    p->desired.store(raw.defaultValue);
    p->applied = raw.defaultValue;
    m_api->setParameter(m_instance, i, raw.defaultValue);
    m_parameters.push_back(std::move(p));
  }
  return true;
}

void NativeDspProgram::process(float *interleavedStereo, int frames)
{
  if (!valid() || !interleavedStereo || frames <= 0) return;
  for (std::size_t i = 0; i < m_parameters.size(); ++i)
  {
    Parameter &p = *m_parameters[i];
    const float v = p.desired.load(std::memory_order_relaxed);
    if (v != p.applied)
    {
      m_api->setParameter(m_instance, i, v);
      p.applied = v;
    }
  }
  m_api->process(m_instance, interleavedStereo, frames, m_sampleRate);
  bool foundNonFinite = false;
  for (int i = 0; i < frames * 2; ++i)
  {
    if (!std::isfinite(interleavedStereo[i]))
    {
      interleavedStereo[i] = 0.0f;
      foundNonFinite = true;
    }
  }
  if (foundNonFinite) m_nonFinite.store(true);
}

void NativeDspProgram::setSampleRate(double sampleRate)
{
  if (sampleRate <= 0.0 || sampleRate == m_sampleRate) return;
  m_sampleRate = sampleRate;
  if (m_api && m_instance) m_api->setSampleRate(m_instance, sampleRate);
}

bool NativeDspProgram::parameterInfo(size_t index, DspParameterInfo &out) const
{
  if (index >= m_parameters.size()) return false;
  out = m_parameters[index]->info;
  return true;
}

double NativeDspProgram::parameterValue(size_t index) const
{
  if (index >= m_parameters.size()) return 0.0;
  return m_parameters[index]->desired.load(std::memory_order_relaxed);
}

void NativeDspProgram::setParameter(size_t index, double value)
{
  if (index >= m_parameters.size() || !std::isfinite(value)) return;
  const auto &info = m_parameters[index]->info;
  value = std::max(info.min, std::min(info.max, value));
  m_parameters[index]->desired.store(static_cast<float>(value), std::memory_order_relaxed);
}
