// LiveProg Studio: EEL2 and native C++ DSP editors with live audio preview.
#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "TextEditor.h"
#include "audio.h"
#include "eel_engine.h"
#include "native_dsp.h"

struct ImFont;

struct ScriptEntry
{
  std::filesystem::path path;
  std::string name;
  std::string title; // custom display name stored as "//title:" in the script
  std::string desc;
  std::string tags;
  int paramCount = 0;
};

// One editable slot in the signal chain: Tab0 -> Tab1 -> Tab2 -> ...
enum class ScriptLanguage { Eel, Cpp };

struct ScriptTab
{
  ScriptLanguage language = ScriptLanguage::Eel;
  std::string title;
  std::unique_ptr<TextEditor> editor;
  std::filesystem::path path;
  std::string loadedText;
  bool dirty = false;
  bool enabled = true; // included in the rendered chain
  std::shared_ptr<EelProgram> program;
  std::shared_ptr<NativeDspProgram> cppProgram;
  std::string compileError;
  int errorLine = 0;
  double lastEditTime = 0.0;
};

class App
{
public:
  bool init(void *hwnd);
  void shutdown();
  void frame();

private:
  void buildFonts();
  void applyStyle();

  void scanFolder(const std::filesystem::path &dir);
  bool findDefaultScriptFolder(std::filesystem::path &out) const;
  void openScript(int index);
  void applyScript(bool quiet);
  void saveScript(bool saveAs);
  void compileToProgram(bool quiet, const std::string &text);

  std::unique_ptr<TextEditor> createEditor(ScriptLanguage language = ScriptLanguage::Eel);
  void addTab(const std::string &title = std::string());
  void addCppTab();
  void closeTab(int index);
  void moveTab(int index, int delta);
  void beginRename(int index);
  void commitRename(bool cancel);
  ScriptTab *activeTab();
  const ScriptTab *activeTab() const;
  DspProgram *activeProgram();
  void rebuildChain();

  void drawMenuBar();
  void drawTabBar();
  void drawLibrary();
  void drawEditor();
  void drawSidebar();
  void drawStatusBar();

  void openFileDialog();
  void openFolderDialog();
  void importScripts();
  void exportScript();
  void syncLibraryEntry(const std::filesystem::path &path, const std::string &title);
  void loadAudioFileDialog();
  void refreshDevices();
  void log(const std::string &message, bool error = false);
  void setStatus(const std::string &message, bool error = false);

  static std::string readFile(const std::filesystem::path &path);
  static bool writeFile(const std::filesystem::path &path, const std::string &text);
  static void readMetadata(const std::filesystem::path &path, ScriptEntry &entry);

  void *m_hwnd = nullptr;
  AudioEngine m_audio;
  std::vector<AudioEngine::DeviceInfo> m_playDevices;
  std::vector<AudioEngine::DeviceInfo> m_capDevices;
  ImFont *m_fontUi = nullptr;
  ImFont *m_fontBold = nullptr;
  ImFont *m_fontMono = nullptr;

  std::filesystem::path m_folder;
  std::vector<ScriptEntry> m_scripts;
  int m_selected = -1;
  char m_search[256] = {0};

  std::vector<ScriptTab> m_tabs;
  int m_activeTab = 0;
  int m_renameTab = -1;   // tab being renamed in the tab bar, -1 = none
  bool m_renameFocus = false;
  char m_renameBuf[96] = {0};
  bool m_autoApply = true;

  float m_meterL = 0.0f, m_meterR = 0.0f;
  float m_meterDbL = -60.0f, m_meterDbR = -60.0f;

  std::string m_status = "Ready";
  bool m_statusIsError = false;
  std::vector<std::pair<std::string, bool>> m_log; // message, isError
  bool m_showLog = true;
  bool m_showLibrary = true; // toggle the left-hand Liveprog library panel
  bool m_showSidebar = true; // toggle the right-hand Audio / Parameters panel
  bool m_showAbout = false;
  float m_uiScale = 1.0f;
};
