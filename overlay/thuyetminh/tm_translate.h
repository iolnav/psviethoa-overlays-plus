/* PSVIETHOA Thuyet Minh PS5: Standalone Offline VietHoa (1:1 FrozenMemory Compare-Text)
 * + Native PS5 HTTPS AI/Free Translator.
 *
 * Runs 100% on PS5 (tm_engine.elf) using libSceNet + libSceSsl + libSceHttp — zero external PC/phone app required.
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#pragma once

#include <string>
#include <vector>

enum TmTranslateMode {
  TM_TR_OFF          = 0, /* Khong dich (chi doc chu tieng Viet san co) */
  TM_TR_OFFLINE_ONLY = 1, /* Chi tra goi Viet Hoa ps5tiengviet + cache offline tren PS5 */
  TM_TR_HYBRID       = 2  /* Uu tien Viet Hoa offline (0 ms) -> Dich Online AI / Google Free */
};

struct TmPresetRegion {
  std::string name;
  int x = 268;
  int y = 832;
  int w = 1382;
  int h = 194;
};

struct TmTrConfig {
  int mode = TM_TR_HYBRID;          /* 0=off, 1=offline, 2=hybrid (offline + online) */
  std::string provider = "auto";    /* "auto", "gemini", "groq", "custom", "google_free" */
  std::string catalog_id;           /* "" = auto-detect by PS5/PS4 TITLE_ID, or explicit id */
  std::string gemini_key;
  std::string gemini_model = "gemini-3.5-flash-lite";
  std::string groq_key;
  std::string groq_model = "llama-3.3-70b-versatile";
  std::string custom_endpoint;      /* e.g. https://api.deepseek.com or https://api.openai.com/v1 */
  std::string custom_key;
  std::string custom_model = "deepseek-chat";
  std::string extra_prompt;         /* optional extra user rule from phone UI */
};

struct TmTrStats {
  bool http_ready = false;
  int catalog_games = 0;
  int active_viethoa_lines = 0;
  int active_unique_keys = 0;
  int active_cache_lines = 0;
  int common_ui_lines = 0;
  int hits_viethoa = 0;
  int hits_cache = 0;
  int hits_online = 0;
  int errors_online = 0;
  int last_script_pos = -1;
  float last_ms = 0.0f;
  std::string active_id;
  std::string active_name;
  std::string active_genre;
  std::string last_engine;
  std::string last_match_kind;
  std::string last_error;
};

struct TmTrResult {
  bool ok = false;
  bool translated = false;
  int script_pos = -1;
  double score = 0.0;
  std::string matched_key;
  std::string match_kind; /* "exact", "following", "near", "opening", "ui", "cache", "online", "orig" */
  std::string text;       /* final Vietnamese text */
  std::string source;     /* "viethoa", "cache", "gemini", "groq", "custom", "google_free", "orig" */
  std::string error;
  float elapsed_ms = 0.0f;
};

void tm_tr_init(const char* viethoa_dir, const char* cache_dir);
void tm_tr_set_active_game(const std::string& ps5_title_id, const std::string& forced_catalog_id);
bool tm_tr_get_preset_regions(const std::string& catalog_id, std::vector<TmPresetRegion>* out);
std::string tm_tr_match_title_id(const std::string& ps5_title_id);

bool tm_tr_needs_translation(const std::string& text);
bool tm_tr_is_fragment_of_recent(const std::string& piece);
void tm_tr_translate(const std::string& src, const TmTrConfig& cfg, bool push_context, TmTrResult* out);
void tm_tr_clear_context();

/* Run 1:1 Console Translator compare-text query or self-test benchmark on PS5 */
std::string tm_tr_compare_test_json(const std::string& query, int after_pos, bool run_suite);

TmTrStats tm_tr_stats();
std::string tm_tr_catalog_json();
bool tm_tr_save_custom_tsv(const std::string& catalog_id, const std::string& tsv_body, int* lines_out, std::string* err_out);
std::string tm_tr_mask_key(const std::string& key);
