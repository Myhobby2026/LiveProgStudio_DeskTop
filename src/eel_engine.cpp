#include "eel_engine.h"

#include <cmath>
#include <cstdlib>
#include <cctype>
#include <cstring>
#include <regex>

#include "eel2/ns-eel.h"
#include "eel2/ns-eel-int.h"
#include "eel2/eel_fft.h"

// EEL2 host stubs. Liveprog runs each VM from a single thread at a time.
void NSEEL_HOSTSTUB_EnterMutex() {}
void NSEEL_HOSTSTUB_LeaveMutex() {}

namespace
{
EEL_F NSEEL_CGEN_CALL eel_tanh(void *, EEL_F *x)
{
  return std::tanh(*x);
}

// ---- Liveprog host intrinsics ---------------------------------------------
// Liveprog scripts pass integer offsets into the EEL RAM ("megabuf") around as
// pointers, so these functions keep their state in RAM at the given offset and
// return the number of slots they consumed.

// 4th-order Butterworth as two cascaded biquads (Q of each section).
constexpr int kSplitSections = 2;
constexpr int kSplitCoefs = 5 * kSplitSections;
constexpr int kSplitStates = 2 * kSplitSections;
constexpr int kSplitStride = kSplitCoefs + kSplitStates;
constexpr int kSplitHeader = 2; // [band count, split count]
constexpr int kSplitMax = 7;    // 8 bands

const double kButterworthQ[kSplitSections] = {0.541196100146197, 1.306562964876377};

int splitterSlots(int splits) { return kSplitHeader + splits * kSplitStride; }

EEL_F *splitterBlock(EEL_F **blocks, int offs, int slots)
{
  if (offs < 0 || slots <= 0) return nullptr;
  // Block-crossing regions cannot be addressed reliably.
  if (offs / NSEEL_RAM_ITEMSPERBLOCK != (offs + slots - 1) / NSEEL_RAM_ITEMSPERBLOCK) return nullptr;
  EEL_F *mem = __NSEEL_RAMAlloc(blocks, static_cast<unsigned int>(offs));
  if (!mem || mem == &nseel_ramalloc_onfail) return nullptr;
  return mem;
}

EEL_F NSEEL_CGEN_CALL eel_iirBandSplitterInit(void *opaque, INT_PTR np, EEL_F **parms)
{
  EEL_F **blocks = static_cast<EEL_F **>(opaque);
  if (np < 3) return 0;
  const int offs = static_cast<int>(*parms[0] + 0.5);
  const double srate = *parms[1];
  const int splits = static_cast<int>(np) - 2;
  if (!(srate > 0.0) || splits < 1 || splits > kSplitMax) return 0;

  const int slots = splitterSlots(splits);
  EEL_F *mem = splitterBlock(blocks, offs, slots);
  if (!mem) return 0;

  mem[0] = splits + 1; // number of bands
  mem[1] = splits;
  for (int s = 0; s < splits; ++s)
  {
    EEL_F *cell = mem + kSplitHeader + s * kSplitStride;
    double fc = *parms[2 + s];
    if (!std::isfinite(fc)) fc = 1000.0;
    fc = std::fmin(std::fmax(fc, 1.0), srate * 0.49);
    const double w0 = 2.0 * 3.14159265358979323846 * fc / srate;
    const double cw = std::cos(w0);
    const double sw = std::sin(w0);
    for (int sec = 0; sec < kSplitSections; ++sec)
    {
      const double alpha = sw / (2.0 * kButterworthQ[sec]);
      const double a0 = 1.0 + alpha;
      EEL_F *c = cell + sec * 5;
      c[0] = (1.0 - cw) * 0.5 / a0;
      c[1] = (1.0 - cw) / a0;
      c[2] = c[0];
      c[3] = (-2.0 * cw) / a0;
      c[4] = (1.0 - alpha) / a0;
      cell[kSplitCoefs + sec * 2 + 0] = 0.0;
      cell[kSplitCoefs + sec * 2 + 1] = 0.0;
    }
  }
  return static_cast<EEL_F>(slots);
}

EEL_F NSEEL_CGEN_CALL eel_iirBandSplitterClearState(void *opaque, INT_PTR np, EEL_F **parms)
{
  EEL_F **blocks = static_cast<EEL_F **>(opaque);
  if (np < 1) return 0;
  const int offs = static_cast<int>(*parms[0] + 0.5);
  EEL_F *mem = splitterBlock(blocks, offs, kSplitHeader);
  if (!mem) return 0;
  const int splits = static_cast<int>(mem[1] + 0.5);
  const int slots = splitterSlots(splits);
  mem = splitterBlock(blocks, offs, slots);
  if (!mem) return 0;
  for (int s = 0; s < splits; ++s)
  {
    EEL_F *cell = mem + kSplitHeader + s * kSplitStride + kSplitCoefs;
    for (int i = 0; i < kSplitStates; ++i) cell[i] = 0.0;
  }
  return 0;
}

EEL_F NSEEL_CGEN_CALL eel_iirBandSplitterProcess(void *opaque, INT_PTR np, EEL_F **parms)
{
  EEL_F **blocks = static_cast<EEL_F **>(opaque);
  if (np < 3) return 0;
  const int offs = static_cast<int>(*parms[0] + 0.5);
  EEL_F *mem = splitterBlock(blocks, offs, kSplitHeader);
  if (!mem) return 0;
  const int splits = static_cast<int>(mem[1] + 0.5);
  if (splits < 1 || splits > kSplitMax) return 0;
  mem = splitterBlock(blocks, offs, splitterSlots(splits));
  if (!mem) return 0;

  const double x = *parms[1];
  // Every splitter filters the dry signal; bands are the differences of the
  // cumulative lowpasses, so the bands always sum back to the input.
  double prev = 0.0;
  int outIndex = 2; // parms[2..] receive band 0..n
  for (int s = 0; s < splits; ++s)
  {
    const EEL_F *c = mem + kSplitHeader + s * kSplitStride;
    EEL_F *state = mem + kSplitHeader + s * kSplitStride + kSplitCoefs;
    double lp = x;
    for (int sec = 0; sec < kSplitSections; ++sec)
    {
      const EEL_F *co = c + sec * 5;
      EEL_F *st = state + sec * 2;
      const double y = co[0] * lp + st[0];
      st[0] = co[1] * lp - co[3] * y + st[1];
      st[1] = co[2] * lp - co[4] * y;
      lp = y;
    }
    if (outIndex < np) *parms[outIndex++] = lp - prev;
    prev = lp;
  }
  if (outIndex < np) *parms[outIndex++] = x - prev;
  while (outIndex < np) *parms[outIndex++] = 0.0;
  return 0;
}

struct EelGlobalInit
{
  EelGlobalInit()
  {
    NSEEL_init();
    EEL_fft_register();
    // Liveprog accepts a few C-style conveniences that stock EEL2 lacks.
    NSEEL_addfunc_retval("tanh", 1, NSEEL_PProc_THIS, &eel_tanh);
    // Butterworth band splitter used by the splitting/EQ scripts.
    NSEEL_addfunc_varparm("IIRBandSplitterInit", 3, NSEEL_PProc_RAM, &eel_iirBandSplitterInit);
    NSEEL_addfunc_exparms("IIRBandSplitterClearState", 1, NSEEL_PProc_RAM,
                          &eel_iirBandSplitterClearState);
    NSEEL_addfunc_varparm("IIRBandSplitterProcess", 3, NSEEL_PProc_RAM, &eel_iirBandSplitterProcess);
  }
  ~EelGlobalInit() { NSEEL_quit(); }
};

void ensureGlobals()
{
  static EelGlobalInit init;
  (void)init;
}

// Converts JSFX-style literals to plain EEL2: "2.f" -> "2.", "$PI" -> "$pi".
std::string normalizeEelSource(const std::string &src)
{
  std::string out;
  out.reserve(src.size());
  bool inString = false;
  bool inLineComment = false;
  for (size_t i = 0; i < src.size();)
  {
    const char c = src[i];
    if (inLineComment)
    {
      out += c;
      if (c == '\n') inLineComment = false;
      ++i;
      continue;
    }
    if (inString)
    {
      out += c;
      if (c == '\\' && i + 1 < src.size())
      {
        out += src[i + 1];
        i += 2;
        continue;
      }
      if (c == '"') inString = false;
      ++i;
      continue;
    }
    if (c == '"') { inString = true; out += c; ++i; continue; }
    if (c == '/' && i + 1 < src.size() && src[i + 1] == '/') { inLineComment = true; out += c; ++i; continue; }
    if (c == '$')
    {
      size_t j = i + 1;
      while (j < src.size() && std::isalpha(static_cast<unsigned char>(src[j]))) ++j;
      const std::string sym = src.substr(i + 1, j - i - 1);
      out += (sym == "PI" || sym == "pi") ? "$pi" : src.substr(i, j - i);
      i = j;
      continue;
    }
    if (std::isdigit(static_cast<unsigned char>(c)))
    {
      size_t j = i;
      bool sawDot = false;
      while (j < src.size() && (std::isdigit(static_cast<unsigned char>(src[j])) || src[j] == '.'))
      {
        if (src[j] == '.') sawDot = true;
        ++j;
      }
      const size_t numEnd = j;
      if (sawDot && j < src.size() && (src[j] == 'f' || src[j] == 'F') &&
          (j + 1 >= src.size() || !std::isalnum(static_cast<unsigned char>(src[j + 1]))))
        ++j;
      out.append(src, i, numEnd - i);
      i = j;
      continue;
    }
    out += c;
    ++i;
  }
  return out;
}

std::string trim(const std::string &s)
{
  size_t a = s.find_first_not_of(" \t\r\n");
  if (a == std::string::npos) return {};
  size_t b = s.find_last_not_of(" \t\r\n");
  return s.substr(a, b - a + 1);
}

bool parseParamLine(const std::string &line, EelParam &out)
{
  static const std::regex re(R"(^[ \t]*(?://[ \t]*)?([A-Za-z_][A-Za-z0-9_]*)[ \t]*:[ \t]*(.+)$)");
  std::smatch m;
  if (!std::regex_match(line, m, re)) return false;

  const std::string name = m[1].str();
  const std::string spec = trim(m[2].str());
  if (spec.empty()) return false;

  out = EelParam{};
  out.name = name;

  size_t gt = std::string::npos;
  if (spec[0] == '{')
  {
    size_t close = spec.find('}');
    if (close == std::string::npos) return false;
    std::string body = spec.substr(1, close - 1);
    size_t pos = 0;
    while (pos <= body.size())
    {
      size_t comma = body.find(',', pos);
      std::string item = body.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos);
      char *endp = nullptr;
      double v = std::strtod(trim(item).c_str(), &endp);
      if (endp == trim(item).c_str()) return false;
      out.enumValues.push_back(v);
      if (comma == std::string::npos) break;
      pos = comma + 1;
    }
    if (out.enumValues.empty()) return false;
    out.isEnum = true;
    out.min = out.enumValues.front();
    out.max = out.enumValues.back();
    out.def = out.enumValues.front();
    out.step = 1.0;
    gt = close;
  }
  else
  {
    char *endp = nullptr;
    const char *cstr = spec.c_str();
    out.def = std::strtod(cstr, &endp);
    if (endp == cstr) return false;
    while (*endp == ' ' || *endp == '\t') ++endp;
    if (*endp != '<') return false;
    gt = static_cast<size_t>(endp - cstr);
    size_t close = spec.find('>', gt);
    if (close == std::string::npos) return false;
    std::string range = spec.substr(gt + 1, close - gt - 1);
    double vals[3] = {0, 0, 0};
    int n = 0;
    size_t pos = 0;
    while (pos <= range.size() && n < 3)
    {
      size_t comma = range.find(',', pos);
      std::string item = trim(range.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos));
      if (!item.empty())
      {
        char *e2 = nullptr;
        double v = std::strtod(item.c_str(), &e2);
        if (e2 == item.c_str()) return false;
        vals[n++] = v;
      }
      if (comma == std::string::npos) break;
      pos = comma + 1;
    }
    if (n < 2) return false;
    out.min = vals[0];
    out.max = vals[1];
    out.step = (n >= 3) ? vals[2] : 0.0;
    if (out.min > out.max) std::swap(out.min, out.max);
    gt = close;
  }

  out.label = trim(spec.substr(gt + 1));
  if (out.label.empty()) out.label = out.name;
  return true;
}

// @init often restates the header defaults ("dB = -8;"). When a script has no
// @slider, the host re-runs @init on a control move to rebuild derived values;
// those restatements would then undo the control, so drop bare top-level
// "param = constant;" lines. Line count is preserved for error messages.
std::string stripParamDefaults(const std::string &code, const std::vector<EelParam> &params)
{
  static const std::regex re(
      R"(^[ \t]*([A-Za-z_][A-Za-z0-9_]*)[ \t]*=[ \t]*[-+]?[0-9]*\.?[0-9]+(?:[eE][-+]?[0-9]+)?[ \t]*;[ \t]*$)");
  std::string out;
  out.reserve(code.size());
  size_t pos = 0;
  while (pos <= code.size())
  {
    size_t nl = code.find('\n', pos);
    const std::string line =
        code.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);

    std::smatch m;
    bool drop = false;
    if (std::regex_match(line, m, re))
    {
      const std::string name = m[1].str();
      for (const auto &p : params)
        if (p.name == name) { drop = true; break; }
    }
    out += drop ? "\n" : line + "\n";

    if (nl == std::string::npos) break;
    pos = nl + 1;
  }
  return out;
}
} // namespace

EelProgram::EelProgram() = default;

EelProgram::~EelProgram() { release(); }

void EelProgram::setSampleRate(double sr)
{
  m_sampleRate = sr;
  if (m_srate) *m_srate = sr;
}

bool EelProgram::parameterInfo(size_t index, DspParameterInfo &out) const
{
  if (index >= params.size()) return false;
  const EelParam &p = params[index];
  out.id = p.name;
  out.label = p.label;
  out.defaultValue = p.def;
  out.min = p.min;
  out.max = p.max;
  out.step = p.step;
  out.isEnum = p.isEnum;
  out.enumValues = p.enumValues;
  return true;
}

double EelProgram::parameterValue(size_t index) const
{
  if (index >= params.size() || !params[index].var) return 0.0;
  return *params[index].var;
}

void EelProgram::setParameter(size_t index, double value)
{
  if (index >= params.size() || !params[index].var) return;
  *params[index].var = value;
  notifySliderChange();
}

void EelProgram::splitSections(const std::string &src,
                               std::vector<EelSection> &sections,
                               std::string &header)
{
  EelSection current;
  int lineNo = 0;
  size_t pos = 0;
  while (pos <= src.size())
  {
    size_t nl = src.find('\n', pos);
    std::string line = src.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    ++lineNo;

    size_t first = line.find_first_not_of(" \t");
    if (first != std::string::npos && line[first] == '@')
    {
      size_t end = first + 1;
      while (end < line.size() && (std::isalnum(static_cast<unsigned char>(line[end])) || line[end] == '_')) ++end;
      std::string name = line.substr(first + 1, end - first - 1);
      if (!current.name.empty() || !trim(current.code).empty())
        sections.push_back(current);
      current = EelSection{};
      current.name = name;
      current.lineOffset = lineNo;
      std::string rest = trim(line.substr(end));
      if (!rest.empty()) current.code += rest + "\n";
    }
    else if (current.name.empty())
    {
      header += line + "\n";
    }
    else
    {
      current.code += line + "\n";
    }

    if (nl == std::string::npos) break;
    pos = nl + 1;
  }
  if (!current.name.empty()) sections.push_back(current);
}

void EelProgram::parseHeader(const std::string &header,
                             std::string &desc, std::string &tags,
                             std::vector<EelParam> &out)
{
  size_t pos = 0;
  while (pos <= header.size())
  {
    size_t nl = header.find('\n', pos);
    std::string line = header.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    std::string t = trim(line);

    if (t.rfind("desc:", 0) == 0 && desc.empty())
    {
      desc = trim(t.substr(5));
    }
    else if (t.rfind("//tags:", 0) == 0)
    {
      tags = trim(t.substr(7));
    }
    else
    {
      EelParam p;
      if (parseParamLine(line, p))
      {
        bool dup = false;
        for (const auto &q : out)
          if (q.name == p.name) { dup = true; break; }
        if (!dup) out.push_back(p);
      }
    }

    if (nl == std::string::npos) break;
    pos = nl + 1;
  }
}

void EelProgram::release()
{
  if (m_sample.handle) NSEEL_code_free(m_sample.handle);
  if (m_block.handle) NSEEL_code_free(m_block.handle);
  if (m_slider.handle) NSEEL_code_free(m_slider.handle);
  if (m_init.handle) NSEEL_code_free(m_init.handle);
  m_sample.handle = m_block.handle = m_slider.handle = m_init.handle = nullptr;

  if (m_vm)
  {
    if (m_gram) NSEEL_VM_FreeGRAM(&m_gram);
    NSEEL_VM_free(m_vm);
  }
  m_vm = nullptr;
  m_gram = nullptr;
  m_srate = m_spl0 = m_spl1 = m_blockSize = m_numCh = nullptr;
  m_valid = false;
}

bool EelProgram::compile(const std::string &source, std::string &error)
{
  ensureGlobals();
  release();

  m_valid = false;
  m_error.clear();
  m_desc.clear();
  m_tags.clear();
  params.clear();
  m_sliderPending = true;
  m_initPending = false;
  m_initOnParamChange = false;

  const std::string normalized = normalizeEelSource(source);
  std::vector<EelSection> sections;
  std::string header;
  splitSections(normalized, sections, header);
  parseHeader(header, m_desc, m_tags, params);

  m_vm = NSEEL_VM_alloc();
  if (!m_vm)
  {
    error = "NSEEL_VM_alloc() failed";
    return false;
  }
  NSEEL_VM_SetGRAM(m_vm, &m_gram);

  m_srate = NSEEL_VM_regvar(m_vm, "srate");
  *m_srate = m_sampleRate;
  m_spl0 = NSEEL_VM_regvar(m_vm, "spl0");
  m_spl1 = NSEEL_VM_regvar(m_vm, "spl1");
  m_blockSize = NSEEL_VM_regvar(m_vm, "samplesblock");
  m_numCh = NSEEL_VM_regvar(m_vm, "num_ch");
  *m_numCh = 2;
  static const char *hostVars[] = {"ts_num", "ts_denom", "bpm", "play_state", "samplepos", "beat_position"};
  for (const char *v : hostVars) *NSEEL_VM_regvar(m_vm, v) = 0.0;

  for (auto &p : params)
  {
    p.var = NSEEL_VM_regvar(m_vm, p.name.c_str());
    if (p.var) *p.var = p.def;
  }

  const int flags = NSEEL_CODE_COMPILE_FLAG_COMMONFUNCS;
  auto pick = [&](const char *name) -> EelSection *
  {
    for (auto &s : sections)
      if (s.name == name) return &s;
    return nullptr;
  };
  if (auto *s = pick("init")) m_init = *s;
  if (auto *s = pick("slider")) m_slider = *s;
  if (auto *s = pick("block")) m_block = *s;
  if (auto *s = pick("sample")) m_sample = *s;

  m_initOnParamChange = m_slider.code.empty() && !m_init.code.empty();
  m_initPending = false;
  if (m_initOnParamChange && !params.empty())
    m_init.code = stripParamDefaults(m_init.code, params);

  EelSection *order[] = {&m_init, &m_slider, &m_block, &m_sample};
  for (EelSection *s : order)
  {
    if (s->code.empty()) continue;
    s->handle = NSEEL_code_compile_ex(m_vm, s->code.c_str(), s->lineOffset, flags);
    if (!s->handle)
    {
      const char *msg = NSEEL_code_getcodeerror(m_vm);
      char buf[64];
      std::snprintf(buf, sizeof(buf), " in @%s", s->name.c_str());
      error = std::string(msg && *msg ? msg : "compile error") + buf;
      release();
      return false;
    }
  }

  if (m_init.handle) NSEEL_code_execute(m_init.handle);
  if (m_slider.handle) NSEEL_code_execute(m_slider.handle);
  m_sliderPending = false;

  for (auto &p : params)
    p.var = NSEEL_VM_getvar(m_vm, p.name.c_str());

  m_valid = true;
  peakL = peakR = 0.0f;
  nonFinite = false;
  return true;
}

void EelProgram::process(float *io, int frames)
{
  if (!m_valid) return;

  *m_blockSize = static_cast<double>(frames);
  *m_srate = m_sampleRate;

  if (m_sliderPending && m_slider.handle)
  {
    NSEEL_code_execute(m_slider.handle);
    m_sliderPending = false;
  }
  else if (m_initPending && m_init.handle)
  {
    NSEEL_code_execute(m_init.handle);
    m_initPending = false;
  }
  if (m_block.handle) NSEEL_code_execute(m_block.handle);

  float pl = 0.0f, pr = 0.0f;
  const bool perSample = m_sample.handle != nullptr;
  for (int i = 0; i < frames; ++i)
  {
    float l = io[i * 2];
    float r = io[i * 2 + 1];
    if (perSample)
    {
      *m_spl0 = l;
      *m_spl1 = r;
      NSEEL_code_execute(m_sample.handle);
      l = static_cast<float>(*m_spl0);
      r = static_cast<float>(*m_spl1);
    }
    if (!std::isfinite(l) || !std::isfinite(r))
    {
      nonFinite = true;
      l = r = 0.0f;
    }
    l = std::fmax(-8.0f, std::fmin(8.0f, l));
    r = std::fmax(-8.0f, std::fmin(8.0f, r));
    io[i * 2] = l;
    io[i * 2 + 1] = r;
    pl = std::fmax(pl, std::fabs(l));
    pr = std::fmax(pr, std::fabs(r));
  }

  peakL = std::fmax(peakL, pl);
  peakR = std::fmax(peakR, pr);
}
