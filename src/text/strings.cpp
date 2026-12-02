#include "strings.hpp"

#include <array>
#include <atomic>
#include <deque>

namespace cz {

// Translation tables (strings_<code>.cpp).
extern const StrEntry kStringsDe[];
extern const size_t kStringsDeCount;
extern const StrEntry kStringsZh[];
extern const size_t kStringsZhCount;
extern const StrEntry kStringsJa[];
extern const size_t kStringsJaCount;

namespace {

using hg::i18n::Lang;

const char* const kEnglish[kStrCount] = {
#define CZ_STR_TEXT(id, english) english,
    CZ_STRINGS(CZ_STR_TEXT)
#undef CZ_STR_TEXT
};

std::atomic<uint8_t> g_lang{static_cast<uint8_t>(Lang::En)};

struct Table {
  const StrEntry* entries;
  size_t count;
};

Table table_for(Lang lang) {
  switch (lang) {
    case Lang::De: return {kStringsDe, kStringsDeCount};
    case Lang::Zh: return {kStringsZh, kStringsZhCount};
    case Lang::Ja: return {kStringsJa, kStringsJaCount};
    default: return {nullptr, 0};
  }
}

// id -> translation as written, built once per language.
const std::array<const char*, kStrCount>& written(Lang lang) {
  static std::array<std::array<const char*, kStrCount>, hg::i18n::kLangCount> tables{};
  static std::array<bool, hg::i18n::kLangCount> built{};
  const size_t l = static_cast<size_t>(lang);
  if (!built[l]) {
    const Table t = table_for(lang);
    for (size_t i = 0; i < t.count; ++i) {
      const size_t id = static_cast<size_t>(t.entries[i].id);
      if (id < kStrCount) tables[l][id] = t.entries[i].text;
    }
    built[l] = true;
  }
  return tables[l];
}

// id -> text as drawn: the translation folded to what this build's font has, else English.
const std::array<const char*, kStrCount>& drawn(Lang lang) {
  static std::array<std::array<const char*, kStrCount>, hg::i18n::kLangCount> tables{};
  static std::array<bool, hg::i18n::kLangCount> built{};
  static std::deque<std::string> folded;  // owns the folded copies; a deque never moves them
  const size_t l = static_cast<size_t>(lang);
  if (!built[l]) {
    const auto& w = written(lang);
    for (size_t i = 0; i < kStrCount; ++i) {
      const char* s = w[i] ? w[i] : kEnglish[i];
      // Tabs and line breaks structure the key page; fold_to_font keeps line breaks only.
      std::string out;
      std::string_view rest(s);
      bool changed = false;
      while (true) {
        const size_t tab = rest.find('\t');
        const std::string part = hg::i18n::fold_to_font(rest.substr(0, tab));
        changed = changed || part != rest.substr(0, tab);
        out += part;
        if (tab == std::string_view::npos) break;
        out += '\t';
        rest.remove_prefix(tab + 1);
      }
      if (changed) {
        folded.push_back(std::move(out));
        s = folded.back().c_str();
      }
      tables[l][i] = s;
    }
    built[l] = true;
  }
  return tables[l];
}

}  // namespace

void set_language(Lang lang) {
  g_lang.store(static_cast<size_t>(lang) < hg::i18n::kLangCount ? static_cast<uint8_t>(lang) : 0);
}

Lang language() { return static_cast<Lang>(g_lang.load()); }

const char* english(Str id) {
  const size_t i = static_cast<size_t>(id);
  return i < kStrCount ? kEnglish[i] : "";
}

const char* translation(Lang lang, Str id) {
  const size_t i = static_cast<size_t>(id);
  if (i >= kStrCount || static_cast<size_t>(lang) >= hg::i18n::kLangCount) return nullptr;
  if (lang == Lang::En) return kEnglish[i];
  return written(lang)[i];
}

const char* tr_in(Lang lang, Str id) {
  const size_t i = static_cast<size_t>(id);
  if (i >= kStrCount) return "";
  if (static_cast<size_t>(lang) >= hg::i18n::kLangCount) lang = Lang::En;
  return drawn(lang)[i];
}

const char* tr(Str id) { return tr_in(language(), id); }

std::string tr(Str id, std::initializer_list<std::string_view> args) { return hg::i18n::format(tr(id), args); }

}  // namespace cz
