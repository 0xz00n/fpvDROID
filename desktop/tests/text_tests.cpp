// The app's words: every text can be filled in (app/text.h) and says nothing of a phone, and what tools/gen_text.cpp
// makes of a strings.xml, and refuses.
#include <cstring>
#include <map>
#include <set>

#include "app/format_spec.h"
#include "app/text.h"
#include "app/text_format.h"
#include "checks.h"

#define main gen_text_main
#include "../tools/gen_text.cpp"
#undef main

using namespace kp::desk;

namespace {
struct Named {
  const char *name, *text;
};
const Named kAll[] = {
#define KP_TXT(name, text) {#name, text},
#define KP_PLURAL(name, one, other) {#name, one}, {#name, other},
#include "text_table.gen.inc"
#undef KP_TXT
#undef KP_PLURAL
};

bool utf8(const char *s) {
  for (const auto *p = reinterpret_cast<const unsigned char *>(s); *p;) {
    const int more = *p < 0x80                 ? 0
                     : *p >= 0xC2 && *p < 0xE0 ? 1
                     : *p >= 0xE0 && *p < 0xF0 ? 2
                     : *p >= 0xF0 && *p < 0xF5 ? 3
                                               : -1;
    if (more < 0) return false;
    p++;
    for (int i = 0; i < more; i++)
      if ((*p++ & 0xC0) != 0x80) return false;
  }
  return true;
}

// Each text with an argument of the type each of its places wants: all are filled in, and each argument is in it.
void every_text_can_be_filled_in() {
  for (const Named &t : kAll) {
    std::vector<Arg> args;
    std::vector<std::string> looks;  // how each argument shows
    std::map<int, char> kinds;
    int next = 0;
    const std::string_view text = t.text;
    for (size_t i = 0; i < text.size(); i++) {
      if (text[i] != '%') continue;
      const FormatSpec f = format_spec(text.substr(i));
      if (f.length == 0 || f.conv == '%') {
        i += f.length ? 1 : 0;
        continue;
      }
      const int n = f.index ? f.index : ++next;
      if (const auto was = kinds.emplace(n, f.conv); was.first->second != f.conv) {
        std::fprintf(stderr, "%s: its argument %d is two things: %s\n", t.name, n, t.text);
        g_failed++;
      }
      i += f.length - 1;
    }
    for (int n = 1; n <= static_cast<int>(kinds.size()); n++) {
      const auto k = kinds.find(n);
      if (k == kinds.end()) {
        std::fprintf(stderr, "%s: no place for argument %d: %s\n", t.name, n, t.text);
        g_failed++;
        break;
      }
      if (k->second == 's')
        args.push_back(Arg("<" + std::to_string(n) + ">")), looks.push_back("<" + std::to_string(n) + ">");
      if (k->second == 'd') args.push_back(Arg(70 + n)), looks.push_back(std::to_string(70 + n));
      if (k->second == 'f') args.push_back(Arg(30.0 + n)), looks.push_back(std::to_string(30 + n));
    }
    CHECK(args.size() <= 6);
    args.resize(6, Arg(0));
    bool good = false;
    const std::string s =
        kinds.empty() ? t.text : fill_in(text, {args[0], args[1], args[2], args[3], args[4], args[5]}, &good);
    bool all = kinds.empty() || good;
    for (const std::string &l : looks) all = all && s.find(l) != std::string::npos;
    g_checks++;
    if (!all || s.empty() || !utf8(s.c_str())) {
      std::fprintf(stderr, "%s cannot be filled in: \"%s\" gives \"%s\"\n", t.name, t.text, s.c_str());
      g_failed++;
    }
  }
}

// A text that speaks of the phone needs words of the desktop's own (res/strings.xml), but for those the desktop never
// shows. A new one of the Android app's fails here until it has them, or stands in this list.
void no_text_speaks_of_a_phone() {
  const std::set<std::string> never_shown = {"goggles_detail",          "usb_check_hot",       "dvr_mic",
                                             "dvr_mic_detail",          "dvr_mic_not_allowed", "dvr_mic_failed",
                                             "status_permission_detail", "usb_mode_detail"};
  const char *of_a_phone[] = {"phone", "Android", "OTG", "gallery", "Movies/", "Download/", " tap ", "Tap "};
  std::set<std::string> seen;
  for (const Named &t : kAll)
    for (const char *word : of_a_phone)
      if (std::strstr(t.text, word)) {
        seen.insert(t.name);
        g_checks++;
        if (never_shown.count(t.name)) continue;
        std::fprintf(stderr, "%s speaks of a phone: \"%s\"\n", t.name, t.text);
        g_failed++;
      }
  SAME(seen.size(), never_shown.size());  // the list has none that is no longer so
}

std::string f(const char *format, std::initializer_list<Arg> args) {
  bool good = false;
  const std::string s = fill_in(format, args, &good);
  return good ? s : "bad: " + s;
}

// As java.util.Formatter fills them in.
void places_are_filled_in_as_android_does() {
  SAME(f("%1$s: %2$s", {"Scaling", "Fit"}), "Scaling: Fit");
  SAME(f("%2$s %1$s %2$s", {"a", "b"}), "b a b");
  SAME(f("%s %d %s", {"a", 2, "c"}), "a 2 c");
  SAME(f("%1$d%%", {54}), "54%");
  SAME(f("%d", {-7}), "-7");
  SAME(f("%s", {7}), "7");
  SAME(f("%,d MHz %,d %,d", {5769, 999, -1234567}), "5,769 MHz 999 -1,234,567");
  SAME(f("%02d:%02d", {3, 45}), "03:45");
  SAME(f("%04d|%-4d|%4d|%+d", {-7, 7, 7, 7}), "-007|7   |   7|+7");
  SAME(f("%.1f GB", {31.44}), "31.4 GB");
  SAME(f("%f", {0.5}), "0.500000");
  SAME(f("%6.1f s", {3.14159}), "   3.1 s");
  SAME(f("%,.2f", {1234567.891}), "1,234,567.89");
  SAME(f("%.2f Hz", {59.94}), "59.94 Hz");
  SAME(f("%.0f %.0f %.0f", {0.5, 1.5, 26.5}), "1 2 27");  // a half goes up (printf: 0 2 26)
  SAME(f("%.1f %.2f", {0.15, 1.005}), "0.2 1.01");       // as the number is written, not as a double holds it
  SAME(f("%.0f %.1f", {-0.4, -0.04}), "0 0.0");          // nought has no sign
  SAME(f("%.0f %.1f", {-26.5, -1.26}), "-27 -1.3");
  SAME(f("%.0f", {40}), "40");                           // a whole number for one with decimals
  SAME(f("%-8s|%8s|%.3s", {"–12", "ab", "abcdef"}), "–12     |      ab|abc");  // by characters, not bytes
  SAME(f("%d", {1LL << 40}), "1099511627776");
  // what cannot be done is left standing and said
  SAME(f("%1$s %2$s", {"a"}), "bad: a %2$s");
  SAME(f("%d", {1.5}), "bad: %d");
  SAME(f("%d", {"x"}), "bad: %d");
  SAME(f("%.0f", {"x"}), "bad: %.0f");
  SAME(f("%q", {1}), "bad: %q");
}

void the_apps_own_texts() {
  SAME(tr(Txt::status_scanning), "Scanning");
  SAME(tr(Txt::percent, {54}), "54%");
  SAME(tr(Txt::hz_fraction, {59.94}), "59.94 Hz");
  SAME(tr(Txt::sample_rate_40), "40");
  SAME(tr(Txt::link_froze), "The adapter's USB link froze.");
  SAME(tr(Plural::stats_restarts, 1, {1}), "1 restart");
  SAME(tr(Plural::stats_restarts, 0, {0}), "0 restarts");
  SAME(tr(Plural::link_froze_often, 3, {3, 2}),
       "The USB link froze 3 times in 2 minutes. Another USB port or adapter may do better.");
  SAME(std::string(raw(Txt::info_lock)), "Lock %1$s%%");
  // the desktop's, not the phone's
  SAME(tr(Txt::status_no_adapter_detail), "Plug the Wi-Fi adapter into a USB 3 port.");
}

// ---- tools/gen_text.cpp ----
// What it makes of a <resources> holding `inside`: "name=text|..." (a plural: one/other), or what it stops with.
std::string made(const std::string &inside, const std::string &over = "") {
  try {
    Texts texts;
    File("a.xml", "<?xml version=\"1.0\"?>\n<!-- x -->\n<resources>\n" + inside + "</resources>\n").read_into(texts);
    if (!over.empty()) File("b.xml", "<resources>" + over + "</resources>").read_into(texts);
    std::string s;
    for (const Text &t : texts.list)
      s += (s.empty() ? "" : "|") + t.name + "=" + (t.plural ? t.one + "/" : "") + t.other;
    return s;
  } catch (const std::exception &e) {
    return e.what();
  }
}

std::string one(const std::string &text) { return made("<string name=\"n\">" + text + "</string>").substr(2); }

void texts_are_read_as_android_reads_them() {
  SAME(one("  Two\n     words\t here "), "Two words here");
  SAME(one("can\\'t say \\\"no\\\" \\\\ \\@ \\? \\#"), "can't say \"no\" \\ @ ? #");
  SAME(one("a\\nb\\tc"), "a\nb\tc");
  SAME(one("\\u221212 \\u00b0C"), "\u221212 °C");
  SAME(one("\"  kept   as it's  \" but   this"), "  kept   as it's   but this");
  SAME(one("Tom &amp; Jerry &lt;3 &#215; &#x2212;"), "Tom & Jerry <3 × −");
  SAME(one("<![CDATA[a <b> & c]]> d"), "a <b> & c d");
  SAME(one("a <b>bold <i>both</i></b> and <xliff:g id=\"x\">%1$s</xliff:g><br/> <!-- no -->end"),
       "a bold both and %1$s end");
  SAME(one("5% of it"), "5% of it");
  SAME(one(""), "");
  SAME(made("<string name=\"a.b\" translatable='false'>x</string><string name=\"e\"/>"), "a_b=x|e=");
  SAME(made("<plurals name=\"p\">\n<item quantity=\"other\">%1$d clips</item><item quantity=\"one\">%1$d "
            "clip</item></plurals>"),
       "p=%1$d clip/%1$d clips");
  SAME(made("<plurals name=\"p\"><item quantity=\"other\">x</item></plurals>"), "p=x/x");
  SAME(made("<string-array name=\"s\"><item>a</item> <item>b</item></string-array>"), "s_0=a|s_1=b");
  // the desktop's over the phone's: the place stays, a new one comes after
  SAME(made("<string name=\"a\">1</string><string name=\"b\">2</string>",
            "<string name=\"c\">3</string><string name=\"a\">4</string>"),
       "a=4|b=2|c=3");
  SAME(literal("a \"b\" \\ c\nd"), R"("a \"b\" \\ c\nd")");
}

void a_mistake_stops_the_build_where_it_is() {
  const auto says = [](const std::string &got, const char *want) {
    g_checks++;
    if (got.find(want) != std::string::npos) return;
    g_failed++;
    std::fprintf(stderr, "a mistake in a strings.xml: \"%s\" does not say \"%s\"\n", got.c_str(), want);
  };
  says(made("<string name=\"a\">x</string>\n\n<string name=\"b\">don't</string>\n"), "a.xml:6: error: an apostrophe");
  says(made("<string name=\"a\">x</string>\n<string name=\"a\">y</string>\n"), "a.xml:5: error: a second \"a\"");
  says(made("<string name=\"a\">a \\q</string>"), "a.xml:4: error: a backslash before q");
  says(made("<string name=\"a\">\\u12</string>"), "four hexadecimal digits");
  says(made("<string name=\"a\">\"open</string>"), "not closed");
  says(made("<string name=\"a\">a & b</string>"), "&amp;");
  says(made("<string name=\"a\">&nbsp;</string>"), "stands for nothing");
  says(made("<string name=\"a\">x"), "error");
  says(made("<string name=\"a\"><b>x</string>"), "</string> where <b> is open");
  says(made("<string>x</string>"), "without a name");
  says(made("<string name=\"1a\">x</string>"), "no name");
  says(made("<dimen name=\"a\">x</dimen>"), "<dimen> is none of");
  says(made("words\n"), "text outside");
  says(made("<string name=\"a\">%1$s is 5%</string>"), "cannot be filled in");
  says(made("<string name=\"a\">%1$q of %2$s</string>"), "cannot be filled in");
  says(made("<string name=\"a\">5%% of it</string>"), "a single %");
  says(made("<plurals name=\"p\"><item quantity=\"one\">x</item></plurals>"), "quantity \"other\"");
  says(made("<plurals name=\"p\"><item quantity=\"few\">x</item></plurals>"), "one and other");
  says(made("<string name=\"a\">x</string>", "<plurals name=\"a\"><item quantity=\"other\">x</item></plurals>"),
       "b.xml:1: error: \"a\" is a <string>");
  says(made("<!-- "), "no end");
}
}  // namespace

int main() {
  every_text_can_be_filled_in();
  no_text_speaks_of_a_phone();
  places_are_filled_in_as_android_does();
  the_apps_own_texts();
  texts_are_read_as_android_reads_them();
  a_mistake_stops_the_build_where_it_is();
  return done("text_tests");
}
