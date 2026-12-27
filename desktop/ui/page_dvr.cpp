// fpvDROID desktop: the menu's DVR tab: Auto-record, HDZero's OSD in the clips, the bitrate, the space kept for the clips,
// and where they are. The Android app's DvrPage.kt; the rules and the words are app/dvr_rules.h's.
#include <iterator>
#include <utility>

#include "app/dvr_rules.h"
#include "app/status_words.h"
#include "core.h"
#include "dialogs.h"
#include "pages.h"

namespace kp::desk::pages {

using namespace ui;

// The choice of a quality; Custom asks for the figure.
void DvrPage::ask_quality(Context &c, std::optional<VideoStd> locked, Codec codec) {
  constexpr int kCustom = static_cast<int>(DvrQuality::Custom);
  std::vector<std::string> labels;
  for (int q = 0; q < kCustom; q++) labels.push_back(quality_words(c.s, static_cast<DvrQuality>(q), locked, codec));
  labels.push_back(tr(Txt::dvr_quality_custom_choice));
  ask_choice(tr(Txt::dvr_bitrate_title), labels, static_cast<int>(c.s.dvr_quality), [store = &c.store](int i) {
    const auto take = [store](DvrQuality q) { store->update([&](Settings &s) { s.dvr_quality = q; }); };
    if (i != kCustom) return take(static_cast<DvrQuality>(i));
    NumberQuestion q;
    q.title = tr(Txt::dvr_bitrate_custom_title);
    q.field = tr(Txt::dvr_bitrate_field);
    q.value = mbps_words(store->get().dvr_bitrate_bps);
    q.decimal = true;
    q.save = [store](const std::string &typed) -> std::string {
      const std::optional<int> bps = parse_mbps(typed);
      if (!bps) return tr(Txt::dvr_bitrate_not_a_number);
      if (*bps < ClipSpec::kLeastBps || *bps > ClipSpec::kMostBps)
        return tr(Txt::dvr_bitrate_unsupported, {mbps_words(ClipSpec::kLeastBps), mbps_words(ClipSpec::kMostBps)});
      store->update([&](Settings &s) {
        s.dvr_quality = DvrQuality::Custom;
        s.dvr_bitrate_bps = *bps;
      });
      return "";
    };
    q.other = tr(Txt::dvr_use_balanced);
    q.on_other = [take] { take(DvrQuality::Balanced); };
    ask_number(std::move(q));
  });
}

void DvrPage::save_in(SettingsStore &store, Actions &on, const std::string &folder) {
  store.update([&](Settings &s) { s.dvr_folder = folder; });
  on.count_clips();
}

// How much of the clips is kept. A limit under what they come to deletes the oldest at once: asked first.
void DvrPage::keep(SettingsStore &store, Actions &on, int gb, std::function<void()> on_no) {
  // (of the folder it is asked about: another may be chosen while the question is there)
  const auto take = [gb, store = &store, on = &on, folder = store.get().dvr_folder] {
    store->update([&](Settings &s) { s.dvr_keep_gb = gb, s.dvr_keep_folder = folder; });
    on->count_clips();
  };
  const std::string question = keep_question(_clips, gb);
  if (question.empty()) take();
  else ask_confirm(tr(Txt::dvr_keep_confirm_title), question, tr(Txt::dvr_keep_delete), take, true, std::move(on_no));
}

void DvrPage::ask_keep(Context &c) {
  const auto keep = [this, store = &c.store, on = &c.on](int gb) { this->keep(*store, *on, gb); };
  constexpr int kChoices = static_cast<int>(std::size(kKeepChoices));
  std::vector<std::string> labels;
  int chosen = kChoices;
  for (int i = 0; i < kChoices; i++) {
    labels.push_back(keep_words(kKeepChoices[i]));
    if (kKeepChoices[i] == keep_in_force(c.s)) chosen = i;
  }
  labels.push_back(tr(Txt::dvr_keep_custom_choice));
  ask_choice(tr(Txt::dvr_keep_title), labels, chosen, [keep, now = keep_in_force(c.s)](int i) {
    if (i < kChoices) return keep(kKeepChoices[i]);
    NumberQuestion q;
    q.title = tr(Txt::dvr_keep_custom_title);
    q.field = tr(Txt::dvr_keep_field);
    q.value = now > 0 ? std::to_string(now) : "";
    q.save = [keep](const std::string &typed) -> std::string {
      const std::optional<int> gb = parse_keep_gb(typed);
      if (!gb) return tr(Txt::dvr_keep_not_a_number, {kMaxKeepGb});
      keep(*gb);
      return "";
    };
    ask_number(std::move(q));
  });
}

void DvrPage::draw(Context &c, const Box &at, const std::function<void()> &pick_folder) {
  Page p("dvr", at, page_pad(at));
  _clips = c.state.clips.folder == c.s.dvr_folder ? c.state.clips : ClipsInfo{};
  // the space set for another folder would delete some of this one's: only if the user says so, and else it is lifted
  if (keep_waits(c.s) && _clips.known && !dialog_open(core()) && !keep_question(_clips, c.s.dvr_keep_gb).empty())
    keep(c.store, c.on, c.s.dvr_keep_gb, [store = &c.store, folder = c.s.dvr_folder] {
      store->update([&](Settings &s) {
        if (keep_waits(s) && s.dvr_folder == folder) s.dvr_keep_gb = 0;
      });
    });
  toggle(p, c, Txt::dvr_auto_record, tr(Txt::dvr_auto_record_detail), &Settings::auto_record);
  p.line();
  toggle(p, c, Txt::dvr_record_osd, tr(Txt::dvr_record_osd_detail), &Settings::dvr_osd);
  p.line();
  const RecordState &rec = c.state.record;
  const auto locked = rec.kind == RecordState::Kind::Off ? std::nullopt : std::optional(rec.std);
  const Codec codec = c.state.encoder.value_or(ClipEncoder{}).codec;
  if (button(p, tr(Txt::dvr_quality), tr(Txt::dvr_quality_detail), quality_words(c.s, c.s.dvr_quality, locked, codec)))
    ask_quality(c, locked, codec);
  p.line();
  if (button(p, tr(Txt::dvr_keep), tr(Txt::dvr_keep_detail), keep_words(keep_in_force(c.s)))) ask_keep(c);
  p.line();

  const std::string &folder = c.s.dvr_folder.empty() ? c.window.clips_folder : c.s.dvr_folder;
  // a line each: a path takes one of its own
  std::string words = _clips.known ? clips_words(_clips) : "";
  if (!folder.empty()) words += (words.empty() ? "" : "\n") + folder;
  if (_clips.known && _clips.free) words += "\n" + tr(Txt::dvr_free, {size_words(*_clips.free)});
  if (button(p, tr(Txt::dvr_recordings), words, tr(Txt::open_folder))) c.on.open_clips_folder();
  if (pick_folder) {
    p.line();
    if (button(p, tr(Txt::dvr_folder), folder, tr(Txt::dvr_folder_choose))) pick_folder();
    if (!c.s.dvr_folder.empty()) {
      const std::string back = tr(Txt::dvr_folder_default);
      const Box line = p.take(28);
      if (text_button("default folder", {line.x - dp(8), line.y, text_width(back, kPicker) + 2 * dp(8), line.h}, back)) {
        save_in(c.store, c.on, "");
      }
      p.gap(8);
    }
  }
  if (const auto &e = c.state.encoder) {
    p.line();
    p.row(tr(Txt::dvr_encoder), e->name.empty() ? tr(Txt::dvr_encoder_none) : e->name, 0, 0);
  }
}

}  // namespace kp::desk::pages
