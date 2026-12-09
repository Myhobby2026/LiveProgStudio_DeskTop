#include "app.h"

#include <windows.h>
#include <commdlg.h>
#include <objbase.h>
#include <shlobj.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <fstream>
#include <sstream>
#include <unordered_set>

#include "imgui.h"
#include "imgui/backends/imgui_impl_win32.h"

namespace
{
constexpr ImGuiWindowFlags kRootFlags =
    ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
    ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoBringToFrontOnFocus |
    ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoScrollbar;

std::string narrow(const std::wstring &w)
{
  if (w.empty()) return {};
  int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, nullptr, 0, nullptr, nullptr);
  std::string s(static_cast<size_t>(len), '\0');
  if (len > 0)
  {
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), -1, s.data(), len, nullptr, nullptr);
    s.resize(static_cast<size_t>(len - 1)); // omit the terminating NUL
  }
  return s;
}

std::wstring widen(const std::string &s)
{
  if (s.empty()) return {};
  int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, nullptr, 0);
  std::wstring w(static_cast<size_t>(len), L'\0');
  if (len > 0)
  {
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), -1, w.data(), len);
    w.resize(static_cast<size_t>(len - 1)); // omit the terminating NUL
  }
  return w;
}

bool copyTextToClipboard(const std::string &text, HWND owner)
{
  const std::wstring wide = widen(text);
  if (!OpenClipboard(owner)) return false;
  EmptyClipboard();
  HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, (wide.size() + 1) * sizeof(wchar_t));
  if (!memory)
  {
    CloseClipboard();
    return false;
  }
  void *data = GlobalLock(memory);
  if (!data)
  {
    GlobalFree(memory);
    CloseClipboard();
    return false;
  }
  std::memcpy(data, wide.c_str(), (wide.size() + 1) * sizeof(wchar_t));
  GlobalUnlock(memory);
  if (!SetClipboardData(CF_UNICODETEXT, memory))
  {
    GlobalFree(memory);
    CloseClipboard();
    return false;
  }
  CloseClipboard();
  return true;
}

std::filesystem::path sessionFilePath()
{
  wchar_t localAppData[MAX_PATH] = {};
  const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", localAppData, MAX_PATH);
  if (!n || n >= MAX_PATH) return {};
  return std::filesystem::path(localAppData) / L"LiveProgStudio" / L"last_project.txt";
}

std::filesystem::path loadLastProject()
{
  const auto file = sessionFilePath();
  if (file.empty()) return {};
  std::ifstream in(file, std::ios::binary);
  std::string path;
  std::getline(in, path);
  if (!path.empty() && path.back() == '\r') path.pop_back();
  return path.empty() ? std::filesystem::path{} : std::filesystem::path(widen(path));
}

void saveLastProject(const std::filesystem::path &project)
{
  const auto file = sessionFilePath();
  if (file.empty() || project.empty()) return;
  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  if (ec) return;
  std::ofstream out(file, std::ios::binary | std::ios::trunc);
  if (out) out << narrow(project.wstring());
}

std::string toLower(std::string s)
{
  std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return s;
}

bool isSupportedDspSource(const std::filesystem::path &path)
{
  const std::string ext = toLower(path.extension().string());
  return ext == ".eel" || ext == ".cpp" || ext == ".cc" || ext == ".cxx";
}

// Stores the tab title inside the script as "//title:" metadata so it survives
// reloading and shows up in the Liveprog library. An empty title removes it.
std::string applyTitleMetadata(const std::string &text, const std::string &title)
{
  std::string out;
  size_t pos = 0;
  while (true)
  {
    const size_t end = text.find('\n', pos);
    const size_t stop = (end == std::string::npos) ? text.size() : end;
    const std::string line = text.substr(pos, stop - pos);
    const size_t first = line.find_first_not_of(" \t");
    const std::string trimmed = (first == std::string::npos) ? std::string() : line.substr(first);
    if (trimmed.rfind("//title:", 0) != 0)
    {
      out += line;
      if (end != std::string::npos) out += '\n';
    }
    if (end == std::string::npos) break;
    pos = end + 1;
    if (pos >= text.size()) break;
  }
  if (title.empty()) return out;
  return "//title: " + title + "\n" + out;
}

// Shown on the tab button and in the sidebar header.
std::string tabDisplayName(const ScriptTab &tab, int index)
{
  if (!tab.title.empty()) return tab.title;
  if (!tab.path.empty()) return tab.path.stem().string();
  return "Tab " + std::to_string(index);
}

// ---- EEL2 syntax highlighting ------------------------------------------------
bool tokenizeEel(const char *in_begin, const char *in_end, const char *&out_begin, const char *&out_end,
                 TextEditor::PaletteIndex &color)
{
  using PI = TextEditor::PaletteIndex;
  static const std::unordered_set<std::string> keywords = {
      "function", "local", "instance", "globals", "this", "loop", "while", "if", "else",
      "return", "import", "desc", "tags", "slider1", "slider2", "slider3", "slider4"};
  static const std::unordered_set<std::string> known = {
      "spl0", "spl1", "srate", "samplesblock", "num_ch", "bpm", "ts_num", "ts_denom",
      "play_state", "samplepos", "beat_position", "ad", "pi",
      "sin", "cos", "tan", "asin", "acos", "atan", "atan2", "sqrt", "abs", "min", "max",
      "pow", "exp", "log", "log10", "floor", "ceil", "int", "rand", "sign", "sqr", "tanh",
      "db2mag", "mag2db", "fft", "ifft", "fft_real", "ifft_real", "fft_permute", "fft_ipermute",
      "convolve_c", "memcpy", "memset", "freembuf", "printf"};

  const char *p = in_begin;
  if (p >= in_end) return false;

  if (*p == ' ' || *p == '\t')
  {
    while (p < in_end && (*p == ' ' || *p == '\t')) ++p;
    out_begin = in_begin;
    out_end = p;
    color = PI::Default;
    return true;
  }
  if (*p == '/' && p + 1 < in_end && p[1] == '/')
  {
    out_begin = p;
    out_end = in_end;
    color = PI::Comment;
    return true;
  }
  if (*p == '/' && p + 1 < in_end && p[1] == '*')
  {
    const char *q = p + 2;
    while (q + 1 < in_end && !(q[0] == '*' && q[1] == '/')) ++q;
    out_begin = p;
    out_end = (q + 1 < in_end) ? q + 2 : in_end;
    color = PI::MultiLineComment;
    return true;
  }
  if (*p == '"')
  {
    const char *q = p + 1;
    while (q < in_end && *q != '"')
    {
      if (*q == '\\' && q + 1 < in_end) ++q;
      ++q;
    }
    out_begin = p;
    out_end = (q < in_end) ? q + 1 : in_end;
    color = PI::String;
    return true;
  }
  if (*p == '@')
  {
    const char *q = p + 1;
    while (q < in_end && (std::isalnum(static_cast<unsigned char>(*q)) || *q == '_')) ++q;
    out_begin = p;
    out_end = q;
    color = PI::Preprocessor;
    return true;
  }
  if (*p == '$')
  {
    const char *q = p + 1;
    while (q < in_end && (std::isalnum(static_cast<unsigned char>(*q)) || *q == '_')) ++q;
    out_begin = p;
    out_end = q;
    color = PI::KnownIdentifier;
    return true;
  }
  if (std::isdigit(static_cast<unsigned char>(*p)) || (*p == '.' && p + 1 < in_end && std::isdigit(static_cast<unsigned char>(p[1]))))
  {
    const char *q = p;
    while (q < in_end && (std::isdigit(static_cast<unsigned char>(*q)) || *q == '.')) ++q;
    if (q < in_end && (*q == 'e' || *q == 'E'))
    {
      ++q;
      if (q < in_end && (*q == '+' || *q == '-')) ++q;
      while (q < in_end && std::isdigit(static_cast<unsigned char>(*q))) ++q;
    }
    out_begin = p;
    out_end = q;
    color = PI::Number;
    return true;
  }
  if (std::isalpha(static_cast<unsigned char>(*p)) || *p == '_')
  {
    const char *q = p;
    while (q < in_end && (std::isalnum(static_cast<unsigned char>(*q)) || *q == '_')) ++q;
    const std::string word(p, q);
    out_begin = p;
    out_end = q;
    if (keywords.count(word)) color = PI::Keyword;
    else if (known.count(word)) color = PI::KnownIdentifier;
    else color = PI::Identifier;
    return true;
  }
  // Punctuation, one character at a time so the colorizer always advances.
  out_begin = p;
  out_end = p + 1;
  color = PI::Punctuation;
  return true;
}

TextEditor::LanguageDefinition makeEelLanguage()
{
  TextEditor::LanguageDefinition lang;
  lang.mName = "EEL2";
  lang.mCaseSensitive = true;
  lang.mCommentStart = "/*";
  lang.mCommentEnd = "*/";
  lang.mSingleLineComment = "//";
  lang.mPreprocChar = '@';
  lang.mAutoIndentation = true;
  lang.mTokenize = tokenizeEel;
  return lang;
}

TextEditor::Palette makeEelPalette()
{
  using PI = TextEditor::PaletteIndex;
  TextEditor::Palette p = TextEditor::GetDarkPalette();
  p[static_cast<int>(PI::Background)] = IM_COL32(22, 24, 30, 255);
  p[static_cast<int>(PI::Default)] = IM_COL32(216, 220, 228, 255);
  p[static_cast<int>(PI::Keyword)] = IM_COL32(196, 130, 235, 255);
  p[static_cast<int>(PI::Number)] = IM_COL32(240, 184, 112, 255);
  p[static_cast<int>(PI::String)] = IM_COL32(148, 205, 148, 255);
  p[static_cast<int>(PI::Identifier)] = IM_COL32(214, 218, 226, 255);
  p[static_cast<int>(PI::KnownIdentifier)] = IM_COL32(110, 190, 230, 255);
  p[static_cast<int>(PI::Preprocessor)] = IM_COL32(255, 138, 96, 255);
  p[static_cast<int>(PI::Comment)] = IM_COL32(112, 122, 138, 255);
  p[static_cast<int>(PI::MultiLineComment)] = IM_COL32(112, 122, 138, 255);
  p[static_cast<int>(PI::Punctuation)] = IM_COL32(150, 156, 168, 255);
  p[static_cast<int>(PI::LineNumber)] = IM_COL32(92, 100, 116, 255);
  p[static_cast<int>(PI::CurrentLineFill)] = IM_COL32(32, 35, 43, 255);
  p[static_cast<int>(PI::CurrentLineFillInactive)] = IM_COL32(28, 31, 38, 255);
  p[static_cast<int>(PI::CurrentLineEdge)] = IM_COL32(58, 64, 78, 255);
  p[static_cast<int>(PI::Selection)] = IM_COL32(58, 66, 110, 255);
  p[static_cast<int>(PI::Cursor)] = IM_COL32(235, 238, 244, 255);
  p[static_cast<int>(PI::ErrorMarker)] = IM_COL32(230, 84, 96, 255);
  return p;
}
} // namespace

bool App::init(void *hwnd)
{
  m_hwnd = hwnd;
  buildFonts();
  applyStyle();

  addTab("Tab 0");

  if (m_audio.start())
    log("Audio device ready at " + std::to_string(static_cast<int>(m_audio.sampleRate())) + " Hz");
  else
    log("Could not open an audio device (preview disabled)", true);
  refreshDevices();

  std::filesystem::path folder;
  const bool hasLibrary = findDefaultScriptFolder(folder);
  if (hasLibrary) scanFolder(folder);

  // Restore the last saved/opened source automatically. If it is no longer
  // available, fall back to the first script in the Liveprog library.
  const std::filesystem::path lastProject = loadLastProject();
  std::error_code ec;
  if (!lastProject.empty() && std::filesystem::is_regular_file(lastProject, ec) && !ec)
  {
    int index = -1;
    for (int i = 0; i < static_cast<int>(m_scripts.size()); ++i)
      if (m_scripts[i].path == lastProject) { index = i; break; }
    if (index < 0)
    {
      ScriptEntry entry;
      entry.path = lastProject;
      entry.name = lastProject.stem().string();
      readMetadata(lastProject, entry);
      m_scripts.push_back(std::move(entry));
      index = static_cast<int>(m_scripts.size()) - 1;
    }
    openScript(index);
  }
  else if (!m_scripts.empty())
  {
    openScript(0);
  }
  else if (!hasLibrary)
  {
    setStatus("No DSP source folder found - use File > Open Folder", true);
  }
  return true;
}

void App::buildFonts()
{
  ImGuiIO &io = ImGui::GetIO();
  m_uiScale = ImGui_ImplWin32_GetDpiScaleForHwnd(static_cast<HWND>(m_hwnd));
  if (m_uiScale < 1.0f) m_uiScale = 1.0f;

  ImFontConfig cfg;
  cfg.OversampleH = 2;
  cfg.OversampleV = 2;
  cfg.PixelSnapH = true;

  const char *uiFont = "C:\\Windows\\Fonts\\segoeui.ttf";
  const char *boldFont = "C:\\Windows\\Fonts\\segoeuib.ttf";
  const char *monoFont = "C:\\Windows\\Fonts\\consola.ttf";
  m_fontUi = io.Fonts->AddFontFromFileTTF(uiFont, 16.0f * m_uiScale, &cfg);
  m_fontBold = io.Fonts->AddFontFromFileTTF(boldFont, 18.0f * m_uiScale, &cfg);
  m_fontMono = io.Fonts->AddFontFromFileTTF(monoFont, 15.0f * m_uiScale, &cfg);
  if (!m_fontUi) m_fontUi = io.Fonts->AddFontDefault();
  if (!m_fontBold) m_fontBold = m_fontUi;
  if (!m_fontMono) m_fontMono = m_fontUi;
}

void App::applyStyle()
{
  ImGui::StyleColorsDark();
  ImGuiStyle &s = ImGui::GetStyle();
  s.WindowRounding = 0.0f;
  s.ChildRounding = 8.0f;
  s.FrameRounding = 6.0f;
  s.GrabRounding = 6.0f;
  s.PopupRounding = 8.0f;
  s.ScrollbarRounding = 8.0f;
  s.WindowPadding = ImVec2(10, 10);
  s.FramePadding = ImVec2(8, 5);
  s.ItemSpacing = ImVec2(8, 6);
  s.ScrollbarSize = 12.0f;
  s.ScaleAllSizes(m_uiScale);

  ImVec4 *c = s.Colors;
  c[ImGuiCol_WindowBg] = ImVec4(0.078f, 0.086f, 0.106f, 1.0f);
  c[ImGuiCol_ChildBg] = ImVec4(0.094f, 0.102f, 0.125f, 1.0f);
  c[ImGuiCol_PopupBg] = ImVec4(0.106f, 0.114f, 0.141f, 0.98f);
  c[ImGuiCol_Border] = ImVec4(0.16f, 0.17f, 0.21f, 1.0f);
  c[ImGuiCol_FrameBg] = ImVec4(0.137f, 0.145f, 0.176f, 1.0f);
  c[ImGuiCol_FrameBgHovered] = ImVec4(0.18f, 0.19f, 0.24f, 1.0f);
  c[ImGuiCol_FrameBgActive] = ImVec4(0.21f, 0.22f, 0.28f, 1.0f);
  c[ImGuiCol_TitleBgActive] = ImVec4(0.11f, 0.12f, 0.15f, 1.0f);
  c[ImGuiCol_Button] = ImVec4(0.16f, 0.17f, 0.22f, 1.0f);
  c[ImGuiCol_ButtonHovered] = ImVec4(0.29f, 0.22f, 0.51f, 1.0f);
  c[ImGuiCol_ButtonActive] = ImVec4(0.36f, 0.27f, 0.64f, 1.0f);
  c[ImGuiCol_Header] = ImVec4(0.22f, 0.18f, 0.38f, 1.0f);
  c[ImGuiCol_HeaderHovered] = ImVec4(0.29f, 0.23f, 0.49f, 1.0f);
  c[ImGuiCol_HeaderActive] = ImVec4(0.35f, 0.27f, 0.60f, 1.0f);
  c[ImGuiCol_SliderGrab] = ImVec4(0.55f, 0.42f, 0.95f, 1.0f);
  c[ImGuiCol_SliderGrabActive] = ImVec4(0.66f, 0.53f, 1.0f, 1.0f);
  c[ImGuiCol_CheckMark] = ImVec4(0.62f, 0.49f, 1.0f, 1.0f);
  c[ImGuiCol_TextSelectedBg] = ImVec4(0.36f, 0.28f, 0.68f, 0.45f);
  c[ImGuiCol_Separator] = ImVec4(0.17f, 0.18f, 0.23f, 1.0f);
}

bool App::findDefaultScriptFolder(std::filesystem::path &out) const
{
  wchar_t exePath[MAX_PATH] = {0};
  GetModuleFileNameW(nullptr, exePath, MAX_PATH);
  std::filesystem::path exeDir = std::filesystem::path(exePath).parent_path();

  const std::filesystem::path candidates[] = {
      exeDir / "scripts" / "Liveprog",
      exeDir / ".." / "scripts" / "Liveprog",
      exeDir / "scripts",
      exeDir / ".." / ".." / ".." / "assets" / "Liveprog",
      std::filesystem::current_path() / "assets" / "Liveprog",
      std::filesystem::current_path() / ".." / "assets" / "Liveprog",
  };
  for (const auto &c : candidates)
  {
    std::error_code ec;
    if (!std::filesystem::is_directory(c, ec)) continue;
    for (auto &e : std::filesystem::directory_iterator(c, ec))
      if (isSupportedDspSource(e.path())) { out = std::filesystem::weakly_canonical(c, ec); return true; }
  }
  return false;
}

void App::scanFolder(const std::filesystem::path &dir)
{
  m_folder = dir;
  m_scripts.clear();
  m_selected = -1;

  std::error_code ec;
  for (auto &e : std::filesystem::directory_iterator(dir, ec))
  {
    std::error_code fileError;
    if (!e.is_regular_file(fileError) || fileError || !isSupportedDspSource(e.path())) continue;
    ScriptEntry entry;
    entry.path = e.path();
    entry.name = e.path().stem().string();
    if (toLower(e.path().extension().string()) == ".eel") readMetadata(e.path(), entry);
    m_scripts.push_back(std::move(entry));
  }
  std::sort(m_scripts.begin(), m_scripts.end(), [](const ScriptEntry &a, const ScriptEntry &b) {
    const std::string an = a.title.empty() ? a.name : a.title;
    const std::string bn = b.title.empty() ? b.name : b.title;
    return toLower(an) < toLower(bn);
  });
  log("Loaded " + std::to_string(m_scripts.size()) + " DSP sources from " + dir.filename().string());
}

std::string App::readFile(const std::filesystem::path &path)
{
  std::ifstream in(path, std::ios::binary);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

bool App::writeFile(const std::filesystem::path &path, const std::string &text)
{
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  if (!out) return false;
  out.write(text.data(), static_cast<std::streamsize>(text.size()));
  return out.good();
}

void App::readMetadata(const std::filesystem::path &path, ScriptEntry &entry)
{
  std::ifstream in(path, std::ios::binary);
  std::string line;
  int lines = 0;
  while (std::getline(in, line) && lines++ < 120)
  {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    const size_t s = line.find_first_not_of(" \t");
    if (s == std::string::npos) continue;
    const std::string t = line.substr(s);

    if (t.rfind("desc:", 0) == 0 && entry.desc.empty())
      entry.desc = t.substr(5);
    else if (t.rfind("//title:", 0) == 0)
      entry.title = t.substr(8);
    else if (t.rfind("//tags:", 0) == 0)
      entry.tags = t.substr(7);
    else if (t.find('<') != std::string::npos && t.find(':') != std::string::npos &&
             t.find('(') == std::string::npos && t[0] != '@')
      ++entry.paramCount;

    while (!entry.desc.empty() && entry.desc.front() == ' ') entry.desc.erase(entry.desc.begin());
    while (!entry.tags.empty() && entry.tags.front() == ' ') entry.tags.erase(entry.tags.begin());
  }
}

std::unique_ptr<TextEditor> App::createEditor(ScriptLanguage language)
{
  auto editor = std::make_unique<TextEditor>();
  editor->SetLanguageDefinition(language == ScriptLanguage::Cpp
                                    ? TextEditor::LanguageDefinition::CPlusPlus()
                                    : makeEelLanguage());
  editor->SetPalette(makeEelPalette());
  editor->SetShowWhitespaces(false);
  editor->SetTabSize(2);
  return editor;
}

void App::addTab(const std::string &title)
{
  ScriptTab tab;
  tab.title = title;
  tab.editor = createEditor(tab.language);
  m_tabs.push_back(std::move(tab));
  m_activeTab = static_cast<int>(m_tabs.size()) - 1;
}

void App::addCppTab()
{
  ScriptTab tab;
  tab.language = ScriptLanguage::Cpp;
  tab.title = "C++ DSP";
  tab.editor = createEditor(ScriptLanguage::Cpp);
  tab.editor->SetText(R"cpp(#include "lp_dsp_api.h"
#include <cstddef>

class GainDsp
{
public:
  static std::size_t parameterCount() { return 1; }
  static LpDspParameterInfo parameterInfo(std::size_t index)
  {
    static const LpDspParameterInfo params[] = {
      LP_DSP_PARAMETER(gain, "Gain", 0.5f, 0.0f, 1.0f, 0.01f),
    };
    return params[index];
  }

  void prepare(double /*sampleRate*/) {}
  void setParameter(std::size_t index, float value)
  {
    if (index == 0) gain = value;
  }
  void process(float *io, int frames, double /*sampleRate*/)
  {
    for (int i = 0; i < frames; ++i)
    {
      io[i * 2] *= gain;
      io[i * 2 + 1] *= gain;
    }
  }

private:
  float gain = 0.5f;
};

LP_DSP_EXPORT(GainDsp)
)cpp");
  tab.dirty = true;
  tab.lastEditTime = ImGui::GetTime();
  m_tabs.push_back(std::move(tab));
  m_activeTab = static_cast<int>(m_tabs.size()) - 1;
  compileToProgram(true, activeTab()->editor->GetText());
}

void App::closeTab(int index)
{
  if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
  if (m_renameTab == index) m_renameTab = -1;
  else if (m_renameTab > index) --m_renameTab;
  m_tabs.erase(m_tabs.begin() + index);
  if (m_tabs.empty()) addTab();
  if (m_activeTab >= static_cast<int>(m_tabs.size())) m_activeTab = static_cast<int>(m_tabs.size()) - 1;
  else if (index < m_activeTab) --m_activeTab;
  rebuildChain();
}

void App::beginRename(int index)
{
  if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
  m_renameTab = index;
  const std::string name = tabDisplayName(m_tabs[index], index);
  std::snprintf(m_renameBuf, sizeof(m_renameBuf), "%s", name.c_str());
  m_renameFocus = true;
}

// cancel = discard the edit; otherwise the typed name becomes the tab title.
// An empty name falls back to the file name / "Tab N" label.
void App::commitRename(bool cancel)
{
  if (m_renameTab < 0 || m_renameTab >= static_cast<int>(m_tabs.size()))
  {
    m_renameTab = -1;
    return;
  }
  ScriptTab &tab = m_tabs[m_renameTab];
  if (!cancel)
  {
    std::string name = m_renameBuf;
    const size_t first = name.find_first_not_of(" \t");
    const size_t last = name.find_last_not_of(" \t");
    name = (first == std::string::npos) ? std::string() : name.substr(first, last - first + 1);
    const std::string fallback = tab.path.empty() ? "Tab " + std::to_string(m_renameTab)
                                                  : tab.path.stem().string();
    if (name.empty() || name == fallback) tab.title.clear();
    else tab.title = name;
  }
  m_renameTab = -1;
}

void App::moveTab(int index, int delta)
{
  const int target = index + delta;
  if (index < 0 || index >= static_cast<int>(m_tabs.size())) return;
  if (target < 0 || target >= static_cast<int>(m_tabs.size())) return;
  m_renameTab = -1;
  std::swap(m_tabs[index], m_tabs[target]);
  if (m_activeTab == index) m_activeTab = target;
  else if (m_activeTab == target) m_activeTab = index;
  rebuildChain();
}

ScriptTab *App::activeTab()
{
  if (m_activeTab < 0 || m_activeTab >= static_cast<int>(m_tabs.size())) return nullptr;
  return &m_tabs[m_activeTab];
}

const ScriptTab *App::activeTab() const
{
  if (m_activeTab < 0 || m_activeTab >= static_cast<int>(m_tabs.size())) return nullptr;
  return &m_tabs[m_activeTab];
}

DspProgram *App::activeProgram()
{
  ScriptTab *tab = activeTab();
  if (!tab) return nullptr;
  return tab->language == ScriptLanguage::Cpp ? static_cast<DspProgram *>(tab->cppProgram.get())
                                               : static_cast<DspProgram *>(tab->program.get());
}

void App::rebuildChain()
{
  std::vector<std::shared_ptr<DspProgram>> chain;
  for (auto &tab : m_tabs)
  {
    if (!tab.enabled) continue;
    if (tab.language == ScriptLanguage::Cpp && tab.cppProgram && tab.cppProgram->valid())
      chain.push_back(tab.cppProgram);
    else if (tab.language == ScriptLanguage::Eel && tab.program && tab.program->valid())
      chain.push_back(tab.program);
  }
  m_audio.setChain(std::move(chain));
}

void App::openScript(int index)
{
  if (index < 0 || index >= static_cast<int>(m_scripts.size())) return;
  m_selected = index;
  const auto &entry = m_scripts[index];

  // Each library script opens in its own tab so it can be appended to the
  // signal chain. The active tab is reused only while it is still empty.
  ScriptTab *tab = activeTab();
  const bool activeIsEmpty = tab && tab->path.empty() && !tab->program && !tab->cppProgram &&
                             tab->editor->GetText().empty();
  if (!activeIsEmpty)
  {
    addTab(entry.title.empty() ? entry.name : entry.title);
    tab = activeTab();
  }
  if (!tab) return;

  const std::string extension = toLower(entry.path.extension().string());
  tab->language = (extension == ".cpp" || extension == ".cc" || extension == ".cxx")
                      ? ScriptLanguage::Cpp : ScriptLanguage::Eel;
  tab->editor = createEditor(tab->language);
  tab->title = entry.title;
  tab->path = entry.path;
  saveLastProject(tab->path);
  tab->loadedText = readFile(entry.path);
  tab->editor->SetText(tab->loadedText);
  tab->editor->SetErrorMarkers({});
  tab->dirty = false;
  tab->compileError.clear();
  tab->errorLine = 0;
  // Do not keep the previous script audible if this one fails to compile.
  tab->program.reset();
  tab->cppProgram.reset();
  applyScript(true);
  rebuildChain();

  const std::wstring title = widen(entry.name + " - LiveProg Studio");
  SetWindowTextW(static_cast<HWND>(m_hwnd), title.c_str());
}

void App::applyScript(bool quiet)
{
  ScriptTab *tab = activeTab();
  if (!tab) return;
  compileToProgram(quiet, tab->editor->GetText());
}

void App::compileToProgram(bool quiet, const std::string &text)
{
  ScriptTab *tab = activeTab();
  if (!tab) return;
  const auto started = std::chrono::steady_clock::now();
  // One build attempt per edit pause; failures must not trigger a build every frame.
  tab->dirty = false;

  if (tab->language == ScriptLanguage::Cpp)
  {
    std::vector<std::pair<std::string, double>> oldValues;
    if (tab->cppProgram)
    {
      for (size_t i = 0; i < tab->cppProgram->parameterCount(); ++i)
      {
        DspParameterInfo info;
        if (tab->cppProgram->parameterInfo(i, info))
          oldValues.emplace_back(info.id, tab->cppProgram->parameterValue(i));
      }
    }

    wchar_t exePath[MAX_PATH] = {};
    const DWORD exeLen = GetModuleFileNameW(nullptr, exePath, MAX_PATH);
    if (exeLen == 0 || exeLen >= MAX_PATH)
    {
      tab->compileError = "Could not locate the Studio executable directory for the C++ SDK header.";
      tab->errorLine = 0;
      setStatus(tab->compileError, true);
      log(tab->compileError, true);
      return;
    }
    std::string error;
    auto program = NativeDspProgram::buildAndLoad(
        text, std::filesystem::path(exePath).parent_path(),
        tab->path.empty() ? std::filesystem::path(exePath).parent_path()
                          : tab->path.parent_path(),
        m_audio.sampleRate(), error);
    if (!program)
    {
      tab->compileError = error;
      tab->errorLine = 0;
      const std::string marker = "NativeDspSource.cpp(";
      const size_t lineAt = error.find(marker);
      if (lineAt != std::string::npos)
      {
        const size_t digits = lineAt + marker.size();
        tab->errorLine = std::atoi(error.c_str() + digits);
        if (tab->errorLine > 0)
        {
          TextEditor::ErrorMarkers markers;
          markers[tab->errorLine] = error;
          tab->editor->SetErrorMarkers(markers);
        }
      }
      else tab->editor->SetErrorMarkers({});
      setStatus(error, true);
      log(error, true);
      return;
    }
    for (size_t i = 0; i < program->parameterCount(); ++i)
    {
      DspParameterInfo info;
      if (!program->parameterInfo(i, info)) continue;
      for (const auto &old : oldValues)
        if (old.first == info.id) { program->setParameter(i, old.second); break; }
    }
    tab->program.reset();
    tab->cppProgram = program;
    tab->editor->SetErrorMarkers({});
    tab->compileError.clear();
    tab->errorLine = 0;
    tab->dirty = false;
    rebuildChain();
    const double ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - started).count();
    char buf[160];
    std::snprintf(buf, sizeof(buf), "T%d C++ DSP built in %.1f ms - %zu parameters",
                  m_activeTab, ms, program->parameterCount());
    if (!quiet) { setStatus(buf); log(buf); }
    return;
  }

  // Preserve user-edited parameter values across recompiles.
  std::vector<std::pair<std::string, double>> oldValues;
  if (tab->program)
    for (const auto &p : tab->program->params)
      if (p.var) oldValues.emplace_back(p.name, *p.var);

  auto program = std::make_shared<EelProgram>();
  program->setSampleRate(m_audio.sampleRate());
  std::string error;
  if (!program->compile(text, error))
  {
    tab->compileError = error;
    tab->errorLine = 0;
    size_t i = 0;
    while (i < error.size() && std::isdigit(static_cast<unsigned char>(error[i]))) ++i;
    if (i > 0 && i < error.size() && error[i] == ':') tab->errorLine = std::atoi(error.c_str());

    if (tab->errorLine > 0)
    {
      TextEditor::ErrorMarkers markers;
      markers[tab->errorLine] = error;
      tab->editor->SetErrorMarkers(markers);
    }
    setStatus(error, true);
    log(error, true);
    return;
  }

  for (auto &p : program->params)
    for (const auto &old : oldValues)
      if (old.first == p.name && p.var) { *p.var = old.second; break; }
  program->notifySliderChange();

  tab->editor->SetErrorMarkers({});
  tab->compileError.clear();
  tab->errorLine = 0;
  tab->program = program;
  tab->dirty = false;
  rebuildChain();

  const double ms =
      std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
  char buf[160];
  std::snprintf(buf, sizeof(buf), "T%d compiled in %.1f ms - %zu parameters", m_activeTab, ms,
                program->params.size());
  if (!quiet)
  {
    setStatus(buf, false);
    log(buf);
  }
}

void App::saveScript(bool saveAs)
{
  ScriptTab *tab = activeTab();
  if (!tab) return;
  std::filesystem::path path = tab->path;
  if (saveAs || path.empty())
  {
    wchar_t file[MAX_PATH] = {0};
    OPENFILENAMEW ofn = {};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = static_cast<HWND>(m_hwnd);
    ofn.lpstrFilter = tab->language == ScriptLanguage::Cpp
                          ? L"C++ source (*.cpp)\0*.cpp\0All files\0*.*\0"
                          : L"EEL2 scripts (*.eel)\0*.eel\0All files\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = tab->language == ScriptLanguage::Cpp ? L"cpp" : L"eel";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameW(&ofn)) return;
    path = file;
  }
  // The tab title travels with the script, so the library shows the same name.
  const std::string text = tab->editor->GetText();
  const std::string saved = tab->language == ScriptLanguage::Cpp ? text : applyTitleMetadata(text, tab->title);
  if (!writeFile(path, saved))
  {
    setStatus("Could not write " + path.string(), true);
    return;
  }
  if (saved != text) tab->editor->SetText(saved);
  tab->path = path;
  saveLastProject(tab->path);
  tab->loadedText = saved;
  tab->dirty = false;
  syncLibraryEntry(path, tab->title);
  setStatus("Saved " + path.filename().string());
  log("Saved " + path.string());
}

void App::openFileDialog()
{
  wchar_t file[MAX_PATH] = {0};
  OPENFILENAMEW ofn = {};
  ofn.lStructSize = sizeof(ofn);
  ofn.hwndOwner = static_cast<HWND>(m_hwnd);
  ofn.lpstrFilter = L"DSP sources (*.eel;*.cpp;*.cc;*.cxx)\0*.eel;*.cpp;*.cc;*.cxx\0All files\0*.*\0";
  ofn.lpstrFile = file;
  ofn.nMaxFile = MAX_PATH;
  ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
  if (!GetOpenFileNameW(&ofn)) return;

  std::filesystem::path p(file);
  if (!m_folder.empty() && p.parent_path() != m_folder) scanFolder(p.parent_path());
  for (size_t i = 0; i < m_scripts.size(); ++i)
    if (m_scripts[i].path == p) { openScript(static_cast<int>(i)); return; }
  ScriptEntry entry;
  entry.path = p;
  entry.name = p.stem().string();
  readMetadata(p, entry);
  m_scripts.push_back(entry);
  openScript(static_cast<int>(m_scripts.size()) - 1);
}

void App::openFolderDialog()
{
  BROWSEINFOW bi = {};
  bi.hwndOwner = static_cast<HWND>(m_hwnd);
  bi.lpszTitle = L"Choose a folder containing DSP source files (.eel, .cpp, .cc, .cxx)";
  bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
  LPITEMIDLIST pidl = SHBrowseForFolderW(&bi);
  if (!pidl) return;
  wchar_t path[MAX_PATH] = {0};
  if (SHGetPathFromIDListW(pidl, path))
  {
    scanFolder(path);
    setStatus("Folder loaded — choose an EEL or C++ source from the library list");
  }
  CoTaskMemFree(pidl);
}

void App::importScripts()
{
  if (m_folder.empty())
  {
    setStatus("Open a library folder first (File > Open Folder)", true);
    return;
  }

  std::vector<wchar_t> buffer(64 * 1024, 0);
  OPENFILENAMEW ofn = {};
  ofn.lStructSize = sizeof(ofn);
  ofn.hwndOwner = static_cast<HWND>(m_hwnd);
  ofn.lpstrFilter = L"DSP sources (*.eel;*.cpp;*.cc;*.cxx)\0*.eel;*.cpp;*.cc;*.cxx\0All files\0*.*\0";
  ofn.lpstrFile = buffer.data();
  ofn.nMaxFile = static_cast<DWORD>(buffer.size());
  ofn.lpstrTitle = L"Import DSP sources into the library";
  ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_ALLOWMULTISELECT | OFN_EXPLORER;
  if (!GetOpenFileNameW(&ofn)) return;

  // Multi-select fills "dir\0name1\0name2\0\0"; single select fills one full path.
  std::vector<std::filesystem::path> files;
  const std::wstring first = buffer.data();
  const wchar_t *p = buffer.data() + first.size() + 1;
  if (*p == 0)
    files.emplace_back(first);
  else
    for (; *p != 0; p += std::wcslen(p) + 1) files.emplace_back(std::filesystem::path(first) / p);

  int copied = 0, skipped = 0;
  std::filesystem::path firstImported;
  for (const auto &src : files)
  {
    const std::filesystem::path dest = m_folder / src.filename();
    std::error_code ec;
    if (std::filesystem::equivalent(src, dest, ec))
    {
      ++skipped;
      continue;
    }
    if (std::filesystem::exists(dest, ec))
    {
      const std::wstring question = L"\"" + dest.filename().wstring() +
                                    L"\" already exists in the library.\n\nReplace it?";
      if (MessageBoxW(static_cast<HWND>(m_hwnd), question.c_str(), L"Import script",
                      MB_YESNO | MB_ICONQUESTION) != IDYES)
      {
        ++skipped;
        continue;
      }
    }
    std::filesystem::copy_file(src, dest, std::filesystem::copy_options::overwrite_existing, ec);
    if (ec)
    {
      log("Import failed for " + narrow(src.filename().wstring()) + ": " + ec.message(), true);
      ++skipped;
      continue;
    }
    ++copied;
    if (firstImported.empty()) firstImported = dest;
  }

  scanFolder(m_folder);
  for (int i = 0; i < static_cast<int>(m_scripts.size()); ++i)
    if (m_scripts[i].path == firstImported)
    {
      openScript(i);
      break;
    }

  const std::string summary = "Imported " + std::to_string(copied) + " script(s)" +
                              (skipped ? ", skipped " + std::to_string(skipped) : std::string());
  log(summary, copied == 0);
}

void App::exportScript()
{
  std::filesystem::path src;
  if (m_selected >= 0 && m_selected < static_cast<int>(m_scripts.size()))
    src = m_scripts[m_selected].path;
  else if (ScriptTab *tab = activeTab(); tab && !tab->path.empty())
    src = tab->path;
  if (src.empty())
  {
    setStatus("Select a script in the library to export", true);
    return;
  }

  wchar_t file[MAX_PATH] = {0};
  std::swprintf(file, MAX_PATH, L"%ls", src.filename().wstring().c_str());
  OPENFILENAMEW ofn = {};
  ofn.lStructSize = sizeof(ofn);
  ofn.hwndOwner = static_cast<HWND>(m_hwnd);
  const bool cppSource = toLower(src.extension().string()) == ".cpp";
  ofn.lpstrFilter = cppSource ? L"C++ source (*.cpp)\0*.cpp\0All files\0*.*\0"
                              : L"EEL2 scripts (*.eel)\0*.eel\0All files\0*.*\0";
  ofn.lpstrFile = file;
  ofn.nMaxFile = MAX_PATH;
  ofn.lpstrDefExt = cppSource ? L"cpp" : L"eel";
  ofn.lpstrTitle = cppSource ? L"Export C++ DSP source" : L"Export script from the Liveprog library";
  ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
  if (!GetSaveFileNameW(&ofn)) return;

  const std::filesystem::path dest(file);
  std::error_code ec;
  std::filesystem::copy_file(src, dest, std::filesystem::copy_options::overwrite_existing, ec);
  if (ec)
  {
    setStatus("Export failed: " + ec.message(), true);
    return;
  }
  log("Exported " + src.filename().string() + " to " + dest.string());
}

// Keeps the library in sync with a saved tab: the tab title is stored in the
// script itself, so refresh the cached entry (and add it if saved into the folder).
void App::syncLibraryEntry(const std::filesystem::path &path, const std::string &title)
{
  if (m_folder.empty()) return;

  std::error_code ec;
  const auto folderCanon = std::filesystem::weakly_canonical(m_folder, ec);
  const auto fileDir = std::filesystem::weakly_canonical(path.parent_path(), ec);
  if (folderCanon != fileDir) return; // saved outside the library folder

  std::filesystem::path selectedPath;
  if (m_selected >= 0 && m_selected < static_cast<int>(m_scripts.size()))
    selectedPath = m_scripts[m_selected].path;

  int found = -1;
  for (int i = 0; i < static_cast<int>(m_scripts.size()); ++i)
    if (m_scripts[i].path == path)
    {
      found = i;
      break;
    }

  if (found < 0)
  {
    ScriptEntry entry;
    entry.path = path;
    entry.name = path.stem().string();
    readMetadata(path, entry);
    m_scripts.push_back(std::move(entry));
    found = static_cast<int>(m_scripts.size()) - 1;
  }
  m_scripts[found].title = title;

  std::sort(m_scripts.begin(), m_scripts.end(), [](const ScriptEntry &a, const ScriptEntry &b) {
    const std::string an = a.title.empty() ? a.name : a.title;
    const std::string bn = b.title.empty() ? b.name : b.title;
    return toLower(an) < toLower(bn);
  });

  m_selected = -1;
  for (int i = 0; i < static_cast<int>(m_scripts.size()); ++i)
    if (m_scripts[i].path == path)
    {
      m_selected = i;
      break;
    }
  if (m_selected < 0)
    for (int i = 0; i < static_cast<int>(m_scripts.size()); ++i)
      if (!selectedPath.empty() && m_scripts[i].path == selectedPath)
      {
        m_selected = i;
        break;
      }
}

void App::loadAudioFileDialog()
{
  wchar_t file[MAX_PATH] = {0};
  OPENFILENAMEW ofn = {};
  ofn.lStructSize = sizeof(ofn);
  ofn.hwndOwner = static_cast<HWND>(m_hwnd);
  ofn.lpstrFilter = L"Audio files\0*.wav;*.flac;*.mp3;*.ogg\0All files\0*.*\0";
  ofn.lpstrFile = file;
  ofn.nMaxFile = MAX_PATH;
  ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
  if (!GetOpenFileNameW(&ofn)) return;

  std::string error;
  if (m_audio.loadFile(narrow(file), error))
  {
    m_audio.setSource(AudioEngine::Source::File);
    log("Loaded audio: " + m_audio.fileName());
  }
  else
  {
    log(error, true);
  }
}

void App::refreshDevices()
{
  m_playDevices = AudioEngine::listDevices(false);
  m_capDevices = AudioEngine::listDevices(true);

  // Drop a selected device that disappeared (unplugged, driver removed).
  const auto gone = [](const std::vector<AudioEngine::DeviceInfo> &list, const std::string &name) {
    if (name.empty()) return false;
    for (const auto &d : list)
      if (d.name == name) return false;
    return true;
  };
  if (gone(m_playDevices, m_audio.playbackDeviceName())) m_audio.setPlaybackDevice("");
  if (gone(m_capDevices, m_audio.captureDeviceName())) m_audio.setCaptureDevice("");
}

void App::log(const std::string &message, bool error)
{
  m_log.emplace_back(message, error);
  if (m_log.size() > 200) m_log.erase(m_log.begin());
  setStatus(message, error);
}

void App::setStatus(const std::string &message, bool error)
{
  m_status = message;
  m_statusIsError = error;
}

void App::shutdown()
{
  if (const ScriptTab *tab = activeTab(); tab && !tab->path.empty())
    saveLastProject(tab->path);
  m_audio.setChain({});
  m_audio.stop();
  m_tabs.clear();
}

void App::frame()
{
  ImGuiIO &io = ImGui::GetIO();
  ImGui::PushFont(m_fontUi);

  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S)) saveScript(false);
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_O)) openFileDialog();
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Enter)) applyScript(false);
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_T)) addTab();
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_W)) closeTab(m_activeTab);
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_L)) m_showLibrary = !m_showLibrary;
  if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_B)) m_showSidebar = !m_showSidebar;
  if (ImGui::IsKeyPressed(ImGuiKey_F2) && m_renameTab < 0) beginRename(m_activeTab);
  if (ImGui::IsKeyPressed(ImGuiKey_F5)) applyScript(false);

  drawMenuBar();

  const ImGuiViewport *vp = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(vp->WorkPos);
  ImGui::SetNextWindowSize(vp->WorkSize);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8 * m_uiScale, 8 * m_uiScale));
  ImGui::Begin("##root", nullptr, kRootFlags);
  ImGui::PopStyleVar();

  const float statusH = 26.0f * m_uiScale;
  const ImVec2 avail = ImGui::GetContentRegionAvail();
  ImGui::BeginChild("##workspace", ImVec2(0, avail.y - statusH), ImGuiChildFlags_None,
                    ImGuiWindowFlags_NoScrollbar);
  const float libW = 250.0f * m_uiScale;
  const float gap = 8.0f * m_uiScale;

  const float sideW = 360.0f * m_uiScale;

  if (m_showLibrary)
  {
    ImGui::BeginChild("##library", ImVec2(libW, 0), ImGuiChildFlags_Border);
    drawLibrary();
    ImGui::EndChild();
    ImGui::SameLine(0, gap);
  }

  if (m_showSidebar)
  {
    ImGui::BeginChild("##center", ImVec2(ImGui::GetContentRegionAvail().x - sideW - gap, 0), ImGuiChildFlags_Border);
    drawEditor();
    ImGui::EndChild();

    ImGui::SameLine(0, gap);
    ImGui::BeginChild("##sidebar", ImVec2(0, 0), ImGuiChildFlags_Border);
    drawSidebar();
    ImGui::EndChild();
  }
  else
  {
    ImGui::BeginChild("##center", ImVec2(ImGui::GetContentRegionAvail().x, 0), ImGuiChildFlags_Border);
    drawEditor();
    ImGui::EndChild();
  }

  ImGui::EndChild(); // workspace
  drawStatusBar();
  ImGui::End(); // root

  float pl = 0.0f, pr = 0.0f;
  m_audio.readPeaks(pl, pr);
  m_meterL = std::fmax(pl, m_meterL * 0.80f);
  m_meterR = std::fmax(pr, m_meterR * 0.80f);

  if (m_showAbout)
  {
    m_showAbout = false;
    ImGui::OpenPopup("About LiveProg Studio");
  }
  if (ImGui::BeginPopupModal("About LiveProg Studio", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
  {
    ImGui::PushFont(m_fontBold);
    ImGui::TextUnformatted("LiveProg Studio");
    ImGui::PopFont();
    ImGui::TextUnformatted("Desktop IDE for Liveprog / JSFX-style EEL2 DSP scripts.");
    ImGui::Spacing();
    ImGui::TextUnformatted("Runtime: Cockos EEL2 (WDL) + miniaudio + Dear ImGui");
    ImGui::TextUnformatted("UI: Dear ImGui + ImGuiColorTextEdit");
    ImGui::Spacing();
    ImGui::TextDisabled("Scripts using Liveprog-native DSP intrinsics");
    ImGui::TextDisabled("(stft*, IIR splitters, polyphase banks) are not supported.");
    ImGui::Spacing();
    if (ImGui::Button("Close", ImVec2(120 * m_uiScale, 0))) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
  }

  ImGui::PopFont();
}

void App::drawMenuBar()
{
  if (!ImGui::BeginMainMenuBar()) return;
  if (ImGui::BeginMenu("File"))
  {
    if (ImGui::MenuItem("Open DSP Source...", "Ctrl+O")) openFileDialog();
    if (ImGui::MenuItem("New C++ DSP")) addCppTab();
    if (ImGui::MenuItem("Open Folder...")) openFolderDialog();
    ImGui::Separator();
    if (ImGui::MenuItem("Save", "Ctrl+S", false, activeTab() && !activeTab()->path.empty())) saveScript(false);
    if (ImGui::MenuItem("Save As...")) saveScript(true);
    if (ImGui::MenuItem("Reload from disk", "F5")) applyScript(false);
    ImGui::Separator();
    if (ImGui::MenuItem("Exit")) PostMessageW(static_cast<HWND>(m_hwnd), WM_CLOSE, 0, 0);
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu("Script"))
  {
    if (ImGui::MenuItem("New tab", "Ctrl+T"))
      addTab();
    if (ImGui::MenuItem("Rename tab...", "F2")) beginRename(m_activeTab);
    if (ImGui::MenuItem("Close tab", "Ctrl+W")) closeTab(m_activeTab);
    ImGui::Separator();
    const ScriptTab *tab = activeTab();
    const char *applyLabel = tab && tab->language == ScriptLanguage::Cpp ? "Build & Run" : "Apply changes";
    if (ImGui::MenuItem(applyLabel, "Ctrl+Enter")) applyScript(false);
    if (ImGui::MenuItem("Revert to saved"))
    {
      if (ScriptTab *tab = activeTab())
      {
        tab->editor->SetText(tab->loadedText);
        applyScript(false);
      }
    }
    ImGui::MenuItem("Auto-apply", nullptr, &m_autoApply);
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu("Audio"))
  {
    bool playing = m_audio.playing();
    if (ImGui::MenuItem(playing ? "Stop" : "Play")) m_audio.setPlaying(!playing);
    bool bypass = m_audio.bypass();
    if (ImGui::MenuItem("Bypass DSP", nullptr, &bypass)) m_audio.setBypass(bypass);
    ImGui::Separator();
    int src = static_cast<int>(m_audio.source());
    if (ImGui::MenuItem("Test tone", nullptr, src == 0)) m_audio.setSource(AudioEngine::Source::Sine);
    if (ImGui::MenuItem("Pink noise", nullptr, src == 1)) m_audio.setSource(AudioEngine::Source::PinkNoise);
    if (ImGui::MenuItem("Sweep", nullptr, src == 2)) m_audio.setSource(AudioEngine::Source::Sweep);
    if (ImGui::MenuItem("Audio file...", nullptr, src == 3)) loadAudioFileDialog();
    if (m_audio.hasFile() && ImGui::MenuItem("Use loaded file", nullptr, src == 3))
      m_audio.setSource(AudioEngine::Source::File);
    ImGui::Separator();
    if (ImGui::MenuItem("System audio (input)", nullptr, src == 4))
      m_audio.setSource(AudioEngine::Source::System);
    if (ImGui::MenuItem("Refresh devices")) refreshDevices();
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu("View"))
  {
    ImGui::MenuItem("Liveprog library", "Ctrl+L", &m_showLibrary);
    ImGui::MenuItem("Audio panel", "Ctrl+B", &m_showSidebar);
    ImGui::MenuItem("Live log", nullptr, &m_showLog);
    ImGui::EndMenu();
  }
  if (ImGui::BeginMenu("Help"))
  {
    if (ImGui::MenuItem("About")) m_showAbout = true;
    ImGui::EndMenu();
  }

  DspProgram *program = activeProgram();
  const char *state = program ? (m_audio.bypass() ? "BYPASSED" : "LIVE") : "NOT COMPILED";
  const ImVec2 textSize = ImGui::CalcTextSize(state);
  ImGui::SameLine(ImGui::GetWindowWidth() - textSize.x - 16 * m_uiScale);
  ImGui::TextColored(program ? (m_audio.bypass() ? ImVec4(0.95f, 0.7f, 0.3f, 1) : ImVec4(0.4f, 0.9f, 0.6f, 1))
                              : ImVec4(0.7f, 0.7f, 0.7f, 1),
                     "%s", state);
  ImGui::EndMainMenuBar();
}

void App::drawLibrary()
{
  ImGui::PushFont(m_fontBold);
  ImGui::TextUnformatted("Liveprog library");
  ImGui::PopFont();
  ImGui::TextDisabled("%s", m_folder.empty() ? "no folder" : m_folder.filename().string().c_str());

  const float halfW = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) * 0.5f;
  ImGui::BeginDisabled(m_folder.empty());
  if (ImGui::Button("Import...", ImVec2(halfW, 0))) importScripts();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    ImGui::SetTooltip("Copy .eel and C++ DSP source files into the library folder");
  ImGui::EndDisabled();
  ImGui::SameLine();
  const bool canExport = m_selected >= 0 || (activeTab() && !activeTab()->path.empty());
  ImGui::BeginDisabled(!canExport);
  if (ImGui::Button("Export...", ImVec2(halfW, 0))) exportScript();
  if (ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
    ImGui::SetTooltip("Copy the selected library script to another location");
  ImGui::EndDisabled();
  ImGui::Spacing();

  ImGui::SetNextItemWidth(-1);
  ImGui::InputTextWithHint("##search", "Search scripts...", m_search, sizeof(m_search));
  ImGui::Spacing();

  const std::string filter = toLower(m_search);
  ImGui::BeginChild("##list", ImVec2(0, 0), ImGuiChildFlags_None);
  for (int i = 0; i < static_cast<int>(m_scripts.size()); ++i)
  {
    const auto &s = m_scripts[i];
    if (!filter.empty())
    {
      const std::string hay = toLower(s.name + " " + s.title + " " + s.desc + " " + s.tags);
      if (hay.find(filter) == std::string::npos) continue;
    }
    ImGui::PushID(i);
    const bool selected = (i == m_selected);
    const std::string label = s.title.empty() ? s.name : s.title;
    if (ImGui::Selectable(label.c_str(), selected, ImGuiSelectableFlags_AllowDoubleClick))
      openScript(i);
    if (ImGui::IsItemHovered())
    {
      const std::string fileName = s.path.filename().string();
      if (!s.desc.empty())
        ImGui::SetTooltip("%s\n%s\n%s\n%zu parameters", s.desc.c_str(), s.tags.c_str(), fileName.c_str(),
                          static_cast<size_t>(s.paramCount));
      else
        ImGui::SetTooltip("%s", fileName.c_str());
    }
    if (!s.tags.empty())
      ImGui::TextDisabled("  %s", s.tags.c_str());
    ImGui::PopID();
  }
  ImGui::EndChild();
}

void App::drawTabBar()
{
  if (ImGui::Button("+ Tab"))
    addTab();
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip("Append a new tab to the signal chain (Ctrl+T)");

  ImGui::SameLine(0, 12.0f * m_uiScale);
  ImGui::Checkbox("Library", &m_showLibrary);
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip("Show or hide the Liveprog library panel to free up screen space (Ctrl+L)");

  ImGui::SameLine(0, 12.0f * m_uiScale);
  ImGui::Checkbox("Audio panel", &m_showSidebar);
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip("Show or hide the Audio controls (source, tone, devices, play/stop) in the right panel (Ctrl+B)");

  int pendingClose = -1;
  int pendingMove = -1, pendingDelta = 0;
  bool chainChanged = false;

  for (int i = 0; i < static_cast<int>(m_tabs.size()); ++i)
  {
    ImGui::SameLine(0, (i == 0 ? 8.0f : 2.0f) * m_uiScale);
    if (i > 0)
    {
      ImGui::TextDisabled("->");
      ImGui::SameLine(0, 2.0f * m_uiScale);
    }

    ScriptTab &tab = m_tabs[i];
    ImGui::PushID(i);
    const bool active = (i == m_activeTab);

    if (m_renameTab == i)
    {
      // Inline rename: Enter or clicking away commits, Escape cancels.
      ImGui::SetNextItemWidth(170.0f * m_uiScale);
      if (m_renameFocus)
      {
        ImGui::SetKeyboardFocusHere();
        m_renameFocus = false;
      }
      ImGui::InputText("##rename", m_renameBuf, sizeof(m_renameBuf),
                       ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
      if (ImGui::IsItemDeactivated())
        commitRename(ImGui::IsKeyPressed(ImGuiKey_Escape));
    }
    else
    {
      std::string label = "T" + std::to_string(i) + "  " + tabDisplayName(tab, i);
      if (!tab.enabled) label += "  (off)";

      if (active) ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(ImGuiCol_HeaderActive));
      if (!tab.enabled) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.55f, 0.57f, 0.63f, 1.0f));
      if (ImGui::Button(label.c_str())) m_activeTab = i;
      if (!tab.enabled) ImGui::PopStyleColor();
      if (active) ImGui::PopStyleColor();

      // Double-click a tab to rename it.
      if (ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
        beginRename(i);

      if (ImGui::IsItemHovered())
        ImGui::SetTooltip("T%d: %s\n%s\n%s\nDouble-click to rename", i, tabDisplayName(tab, i).c_str(),
                          tab.path.empty() ? "no file loaded" : tab.path.filename().string().c_str(),
                          (tab.program || tab.cppProgram) ? "compiled" : "not compiled");
    }

    if (ImGui::BeginPopupContextItem("##tabctx"))
    {
      if (ImGui::MenuItem("Rename...", "F2")) beginRename(i);
      ImGui::Separator();
      if (ImGui::MenuItem("Include in signal chain", nullptr, &tab.enabled)) chainChanged = true;
      if (ImGui::MenuItem("Move left", nullptr, false, i > 0))
      {
        pendingMove = i;
        pendingDelta = -1;
      }
      if (ImGui::MenuItem("Move right", nullptr, false, i + 1 < static_cast<int>(m_tabs.size())))
      {
        pendingMove = i;
        pendingDelta = 1;
      }
      ImGui::Separator();
      if (ImGui::MenuItem("Close tab", "Ctrl+W")) pendingClose = i;
      ImGui::EndPopup();
    }
    ImGui::PopID();
  }

  if (chainChanged) rebuildChain();
  if (pendingMove >= 0) moveTab(pendingMove, pendingDelta);
  if (pendingClose >= 0) closeTab(pendingClose);
}

void App::drawEditor()
{
  drawTabBar();

  ScriptTab *tab = activeTab();
  if (!tab) return;

  ImGui::Separator();

  if (ImGui::Button(tab->language == ScriptLanguage::Cpp ? "Build & Run" : "Apply"))
    applyScript(false);
  ImGui::SameLine();
  ImGui::TextDisabled("%s", tab->language == ScriptLanguage::Cpp ? "Native C++ DSP" : "EEL/JSFX");
  ImGui::SameLine();
  if (ImGui::Button("Revert"))
  {
    tab->editor->SetText(tab->loadedText);
    applyScript(false);
  }
  ImGui::SameLine();
  if (ImGui::Button("Save")) saveScript(false);
  ImGui::SameLine();
  ImGui::Checkbox("Auto", &m_autoApply);
  ImGui::SameLine();
  bool bypass = m_audio.bypass();
  if (ImGui::Checkbox("Bypass", &bypass)) m_audio.setBypass(bypass);
  ImGui::SameLine();
  bool inChain = tab->enabled;
  if (ImGui::Checkbox("In chain", &inChain))
  {
    tab->enabled = inChain;
    rebuildChain();
  }
  ImGui::SameLine();
  if (ImGui::Button("<")) { moveTab(m_activeTab, -1); tab = activeTab(); }
  ImGui::SameLine();
  if (ImGui::Button(">")) { moveTab(m_activeTab, 1); tab = activeTab(); }
  if (!tab) return;
  ImGui::SameLine();
  ImGui::TextDisabled("%s", tab->dirty ? "modified" : "saved");

  if (ImGui::IsItemHovered()) ImGui::SetTooltip("Ctrl+Enter to compile this tab");

  ImGui::Separator();

  ImGui::PushFont(m_fontMono);
  const ImVec2 size(0, ImGui::GetContentRegionAvail().y - 4 * m_uiScale);
  tab->editor->Render("##eel", size, false);
  ImGui::PopFont();

  if (tab->editor->IsTextChanged())
  {
    tab->dirty = true;
    tab->lastEditTime = ImGui::GetTime();
  }

  const double compileDebounce = tab->language == ScriptLanguage::Cpp ? 1.5 : 0.8;
  if (m_autoApply && tab->dirty && (ImGui::GetTime() - tab->lastEditTime) > compileDebounce)
    applyScript(true);
}

void App::drawSidebar()
{
  ScriptTab *tab = activeTab();
  DspProgram *program = activeProgram();

  ImGui::PushFont(m_fontBold);
  ImGui::TextUnformatted(tab ? tabDisplayName(*tab, m_activeTab).c_str() : "No tab");
  ImGui::PopFont();

  if (tab)
  {
    ImGui::TextDisabled("T%d  |  %s", m_activeTab, tab->enabled ? "in chain" : "off");
    if (!tab->path.empty()) ImGui::TextDisabled("%s", tab->path.filename().string().c_str());
    for (const auto &entry : m_scripts)
    {
      if (entry.path != tab->path) continue;
      if (!entry.desc.empty()) ImGui::TextWrapped("%s", entry.desc.c_str());
      if (!entry.tags.empty()) ImGui::TextDisabled("%s", entry.tags.c_str());
      break;
    }
  }

  if (tab && !tab->compileError.empty())
  {
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.42f, 0.45f, 1.0f));
    ImGui::TextWrapped("%s", tab->compileError.c_str());
    ImGui::PopStyleColor();
  }

  ImGui::Spacing();
  ImGui::SeparatorText("Master volume");
  float gain = m_audio.gainDb();
  ImGui::SetNextItemWidth(-64.0f * m_uiScale);
  if (ImGui::SliderFloat("##master", &gain, -60.0f, 12.0f, "%.1f dB"))
    m_audio.setGainDb(gain);
  if (ImGui::IsItemHovered())
    ImGui::SetTooltip("Final output level, applied after the whole signal chain.\nCtrl+click to type a value.");
  ImGui::SameLine();
  if (ImGui::Button("0 dB", ImVec2(58.0f * m_uiScale, 0))) m_audio.setGainDb(0.0f);
  if (ImGui::IsItemHovered()) ImGui::SetTooltip("Reset to unity gain (0 dB)");

  ImGui::SeparatorText("Parameters");
  if (!program)
  {
    ImGui::TextDisabled("Build/apply this DSP to see its parameters.");
  }
  else if (program->parameterCount() == 0)
  {
    ImGui::TextDisabled("This DSP exposes no parameters.");
  }
  else
  {
    ImGui::BeginChild("##params", ImVec2(0, ImGui::GetContentRegionAvail().y * 0.55f), ImGuiChildFlags_None);
    for (size_t index = 0; index < program->parameterCount(); ++index)
    {
      DspParameterInfo p;
      if (!program->parameterInfo(index, p)) continue;
      ImGui::PushID(p.id.c_str());
      ImGui::TextUnformatted(p.label.c_str());
      if (ImGui::IsItemHovered()) ImGui::SetTooltip("%s  [%.6g .. %.6g]", p.id.c_str(), p.min, p.max);
      ImGui::SetNextItemWidth(-1);
      double v = program->parameterValue(index);
      bool changed = false;
      if (p.isEnum && !p.enumValues.empty())
      {
        int current = 0;
        for (size_t i = 0; i < p.enumValues.size(); ++i)
          if (std::fabs(p.enumValues[i] - v) < 1e-9) current = static_cast<int>(i);
        std::string preview = std::to_string(static_cast<long long>(p.enumValues[current]));
        if (ImGui::BeginCombo("##combo", preview.c_str()))
        {
          for (size_t i = 0; i < p.enumValues.size(); ++i)
          {
            const std::string item = std::to_string(static_cast<long long>(p.enumValues[i]));
            if (ImGui::Selectable(item.c_str(), static_cast<int>(i) == current))
            { v = p.enumValues[i]; changed = true; }
          }
          ImGui::EndCombo();
        }
      }
      else if (p.min == 0.0 && p.max == 1.0 && p.step == 1.0)
      {
        bool checked = v > 0.5;
        if (ImGui::Checkbox("##check", &checked))
        { v = checked ? 1.0 : 0.0; changed = true; }
      }
      else
      {
        float fv = static_cast<float>(v);
        const char *fmt = (p.step >= 1.0) ? "%.0f" : (p.step >= 0.1 ? "%.2f" : "%.3f");
        if (ImGui::SliderFloat("##slider", &fv, static_cast<float>(p.min),
                               static_cast<float>(p.max), fmt))
        { v = fv; changed = true; }
      }
      if (changed) program->setParameter(index, v);
      ImGui::Spacing();
      ImGui::PopID();
    }
    ImGui::EndChild();
  }

    ImGui::SeparatorText("Audio");

  const char *sources[] = {"Test tone", "Pink noise", "Sweep", "Audio file", "System audio (input)"};
  int src = static_cast<int>(m_audio.source());
  ImGui::SetNextItemWidth(-1);
  if (ImGui::Combo("##source", &src, sources, IM_ARRAYSIZE(sources)))
  {
    if (src == 3 && !m_audio.hasFile()) loadAudioFileDialog();
    else m_audio.setSource(static_cast<AudioEngine::Source>(src));
  }

  if (m_audio.source() == AudioEngine::Source::Sine)
  {
    float hz = m_audio.toneHz();
    ImGui::SetNextItemWidth(-1);
    if (ImGui::SliderFloat("##tone", &hz, 40.0f, 2000.0f, "%.0f Hz", ImGuiSliderFlags_Logarithmic))
      m_audio.setToneHz(hz);
  }
  else if (m_audio.source() == AudioEngine::Source::File)
  {
    ImGui::TextDisabled("%s", m_audio.hasFile() ? m_audio.fileName().c_str() : "no file loaded");
    if (ImGui::Button("Load audio file...", ImVec2(-1, 0))) loadAudioFileDialog();
  }

  if (m_audio.source() == AudioEngine::Source::System)
  {
    if (m_audio.captureError().empty())
      ImGui::TextDisabled("Processing the selected input device live.");
    else
      ImGui::TextColored(ImVec4(0.95f, 0.55f, 0.3f, 1.0f), "%s", m_audio.captureError().c_str());
  }

  ImGui::Spacing();
  ImGui::TextDisabled("Output");
  ImGui::SetNextItemWidth(-1);
  if (ImGui::BeginCombo("##outdev", m_audio.playbackDeviceName().empty() ? "Default output"
                                                                          : m_audio.playbackDeviceName().c_str()))
  {
    if (ImGui::Selectable("Default output", m_audio.playbackDeviceName().empty())) m_audio.setPlaybackDevice("");
    for (const auto &d : m_playDevices)
    {
      const std::string label = d.isDefault ? d.name + "  (default)" : d.name;
      if (ImGui::Selectable(label.c_str(), m_audio.playbackDeviceName() == d.name))
        m_audio.setPlaybackDevice(d.name);
    }
    ImGui::EndCombo();
  }

  ImGui::TextDisabled("Input");
  ImGui::SetNextItemWidth(-1);
  if (ImGui::BeginCombo("##indev", m_audio.captureDeviceName().empty() ? "Default input"
                                                                        : m_audio.captureDeviceName().c_str()))
  {
    if (ImGui::Selectable("Default input", m_audio.captureDeviceName().empty())) m_audio.setCaptureDevice("");
    for (const auto &d : m_capDevices)
    {
      const std::string label = d.isDefault ? d.name + "  (default)" : d.name;
      if (ImGui::Selectable(label.c_str(), m_audio.captureDeviceName() == d.name))
        m_audio.setCaptureDevice(d.name);
    }
    ImGui::EndCombo();
  }

  if (m_audio.source() == AudioEngine::Source::System)
  {
    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.62f, 0.72f, 0.85f, 1.0f));
    ImGui::TextWrapped("System-wide: set Windows playback to VB-CABLE Input, then pick "
                       "CABLE Output as the input here and your speakers as output.");
    ImGui::PopStyleColor();
  }

  bool playing = m_audio.playing();
  if (ImGui::Button(playing ? "Stop" : "Play", ImVec2(90 * m_uiScale, 0))) m_audio.setPlaying(!playing);
  ImGui::SameLine();
  bool bypass = m_audio.bypass();
  if (ImGui::Checkbox("Bypass DSP", &bypass)) m_audio.setBypass(bypass);

  const float dbL = m_meterL > 1e-6f ? 20.0f * std::log10(m_meterL) : -60.0f;
  const float dbR = m_meterR > 1e-6f ? 20.0f * std::log10(m_meterR) : -60.0f;
  char overlay[32];
  std::snprintf(overlay, sizeof(overlay), "L %.1f dB", std::fmax(dbL, -60.0f));
  ImGui::PushStyleColor(ImGuiCol_PlotHistogram, ImVec4(0.49f, 0.36f, 0.95f, 1));
  ImGui::ProgressBar(std::fmax(0.0f, (dbL + 60.0f) / 60.0f), ImVec2(-1, 14 * m_uiScale), overlay);
  std::snprintf(overlay, sizeof(overlay), "R %.1f dB", std::fmax(dbR, -60.0f));
  ImGui::ProgressBar(std::fmax(0.0f, (dbR + 60.0f) / 60.0f), ImVec2(-1, 14 * m_uiScale), overlay);
  ImGui::PopStyleColor();

  if (program && program->hasNonFinite())
  {
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.95f, 0.55f, 0.3f, 1.0f));
    ImGui::TextWrapped("Output produced NaN/Inf and was muted.");
    ImGui::PopStyleColor();
  }
}

void App::drawStatusBar()
{
  ImGui::Spacing();
  const ImVec4 color = m_statusIsError ? ImVec4(0.95f, 0.42f, 0.45f, 1.0f) : ImVec4(0.62f, 0.72f, 0.85f, 1.0f);
  ImGui::TextColored(color, "%s", m_status.c_str());

  if (m_showLog && ImGui::IsItemClicked()) ImGui::OpenPopup("##log");
  if (ImGui::BeginPopup("##log"))
  {
    ImGui::TextUnformatted("Session log");
    if (ImGui::Button("Copy latest error"))
    {
      const auto it = std::find_if(m_log.rbegin(), m_log.rend(),
                                   [](const auto &entry) { return entry.second; });
      if (it == m_log.rend())
        setStatus("No error in the session log", true);
      else
        setStatus(copyTextToClipboard(it->first, static_cast<HWND>(m_hwnd))
                      ? "Latest error copied — paste it into chat"
                      : "Could not access the Windows clipboard", false);
    }
    ImGui::SameLine();
    if (ImGui::Button("Copy all log"))
    {
      std::string text;
      for (auto it = m_log.rbegin(); it != m_log.rend(); ++it)
      {
        text += it->first;
        text += "\n\n";
      }
      setStatus(copyTextToClipboard(text, static_cast<HWND>(m_hwnd))
                    ? "Session log copied — paste it into chat"
                    : "Could not access the Windows clipboard", false);
    }
    ImGui::Separator();
    for (auto it = m_log.rbegin(); it != m_log.rend(); ++it)
      ImGui::TextColored(it->second ? ImVec4(0.95f, 0.42f, 0.45f, 1) : ImVec4(0.8f, 0.82f, 0.88f, 1),
                         "%s", it->first.c_str());
    ImGui::EndPopup();
  }

  int chainLen = 0;
  for (const auto &tab : m_tabs)
    if (tab.enabled && ((tab.language == ScriptLanguage::Cpp && tab.cppProgram && tab.cppProgram->valid()) ||
                        (tab.language == ScriptLanguage::Eel && tab.program && tab.program->valid()))) ++chainLen;

  char right[160];
  std::snprintf(right, sizeof(right), "chain %d of %zu tabs  |  %d Hz  |  T%d: %zu params", chainLen,
                m_tabs.size(), static_cast<int>(m_audio.sampleRate()), m_activeTab + 1,
                activeProgram() ? activeProgram()->parameterCount() : 0);
  const float w = ImGui::CalcTextSize(right).x;
  ImGui::SameLine(ImGui::GetWindowWidth() - w - 12 * m_uiScale);
  ImGui::TextDisabled("%s", right);
}
