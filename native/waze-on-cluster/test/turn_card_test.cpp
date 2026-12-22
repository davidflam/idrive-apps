// SPDX-License-Identifier: GPL-3.0-or-later
/* Host test of the turn card (turn_card.h), its text (card_font.h) and
 * its setting (turn_card_setting.h): the kinds by name; the text decoded
 * from UTF-8, accents kept, a letter the font lacks folded or '?', a line
 * too wide cut with an ellipsis; the road font's packs (card_pack.h) mapped
 * only for a road name with their script, one try for a pack that is
 * missing or not one, each script's letters, Arabic joined, Hebrew and
 * Arabic in display order, Thai tone marks raised; a card with a plate, an arrow and text, a
 * plain mark for an arrow not known, and none for no manoeuvre; mirrored
 * arrows; roads not taken grey; a change of the distance alone touching
 * only the text's rows; the time left's segment after a divider, the text
 * before it ending at the divider, none without a time left; the compact
 * card, all on one line, the segment at its end; the app's example over the
 * navigation's manoeuvre until it ends, on its own once its time is up
 * (card_choice.h); the setting as the configuration says without a saved
 * choice over CarPlay's map and off over Android Auto's, the app's choice
 * kept across a restart and over either map, other values refused or read
 * as off. */
#include <cmath>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "card_choice.h"
#include "card_font.h"
#include "card_pack.h"
#include "turn_card.h"
#include "turn_card_setting.h"

using namespace woc;

static int failures;

static void ok(const char *name, bool cond)
{
    std::printf("%-4s %s\n", cond ? "ok" : "FAIL", name);
    if (!cond) failures++;
}

static const uint8_t *at(const std::vector<uint8_t> &c, unsigned x, unsigned y)
{
    return &c[((size_t)y * kTurnCardW + x) * 4];
}

/* grey (a road not taken, 118,126,140) pixels in a rectangle */
static unsigned grey(const std::vector<uint8_t> &c, unsigned x0, unsigned y0, unsigned x1, unsigned y1)
{
    unsigned n = 0;
    for (unsigned y = y0; y < y1; y++)
        for (unsigned x = x0; x < x1; x++) {
            const uint8_t *p = at(c, x, y);
            n += p[0] >= 112 && p[0] <= 124 && p[2] >= 134 && p[2] <= 146 && p[3] > 240;
        }
    return n;
}

/* white pixels in a rectangle */
static unsigned white(const std::vector<uint8_t> &c, unsigned x0, unsigned y0, unsigned x1, unsigned y1)
{
    unsigned n = 0;
    for (unsigned y = y0; y < y1; y++)
        for (unsigned x = x0; x < x1; x++)
            n += at(c, x, y)[0] > 240 && at(c, x, y)[3] > 240;
    return n;
}

/* the time left's divider (96,102,112) in a rectangle */
static unsigned divider(const std::vector<uint8_t> &c, unsigned x0, unsigned y0, unsigned x1, unsigned y1)
{
    unsigned n = 0;
    for (unsigned y = y0; y < y1; y++)
        for (unsigned x = x0; x < x1; x++) {
            const uint8_t *p = at(c, x, y);
            n += p[0] == 96 && p[1] == 102 && p[2] == 112 && p[3] == 255;
        }
    return n;
}

/* the road's light blue-grey text (200,208,220) in a rectangle, its glyphs'
 * cores: light, bluer than red, not white */
static unsigned light(const std::vector<uint8_t> &c, unsigned x0, unsigned y0, unsigned x1, unsigned y1)
{
    unsigned n = 0;
    for (unsigned y = y0; y < y1; y++)
        for (unsigned x = x0; x < x1; x++) {
            const uint8_t *p = at(c, x, y);
            n += p[0] > 150 && p[0] <= 240 && p[2] > p[0] && p[3] > 200;
        }
    return n;
}

static std::vector<uint32_t> points(const std::vector<CardRun> &runs)
{
    std::vector<uint32_t> out;
    for (const CardRun &r : runs)
        out.push_back(r.g->cp);
    return out;
}

static bool none_mapped()
{
    for (int p = 0; p < (int)CardPack::Count; p++)
        if (card_pack_mapped((CardPack)p))
            return false;
    return true;
}

static bool only_mapped(std::initializer_list<CardPack> packs)
{
    for (int p = 0; p < (int)CardPack::Count; p++) {
        bool want = false;
        for (CardPack q : packs)
            want = want || q == (CardPack)p;
        if (card_pack_mapped((CardPack)p) != want)
            return false;
    }
    return true;
}

static std::string scratch_dir()
{
    char d[] = "/tmp/woc-card-packs-XXXXXX";
    return mkdtemp(d) ? d : "";
}

static void write_file(const std::string &path, const std::string &data)
{
    std::ofstream(path, std::ios::binary) << data;
}

static std::string read_file(const std::string &path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

/* the road font's packs, each script, the order and the cut */
static void scripts_test()
{
    const CardFont &road = card_font_road(), &dist = card_font_distance();
    Maneuver m;
    m.kind = Maneuver::Left;
    m.distance = "200 m";
    std::vector<uint8_t> card;

    /* lazy: none mapped for Latin, Greek and Cyrillic, at their first use
     * only the one a road name needs */
    card_pack_dir(WOC_FONTS);
    m.road = u8"Av. São José – Αθήνα / Москва «1»";
    render_turn_card(m, &card);
    render_turn_card(m, &card, true);
    ok("packs: none mapped for Latin, Greek and Cyrillic road names", none_mapped());
    card_line(dist, u8"테헤란로", 999, nullptr);
    ok("packs: none for the distance's font", none_mapped());
    m.road = u8"테헤란로 123";
    render_turn_card(m, &card);
    ok("packs: a Korean road name maps the Korean one alone", only_mapped({CardPack::Ko}));
    ok("text: the road's Korean, from its pack",
       points(card_line(road, u8"테헤란로 123", 999, nullptr)) ==
           std::vector<uint32_t>({0xD14C, 0xD5E4, 0xB780, 0xB85C, ' ', '1', '2', '3'}));
    ok("text: a Hangul syllable past KS X 1001 as ?",
       points(card_line(road, u8"똠로", 999, nullptr)) == std::vector<uint32_t>({'?', 0xB85C}));
    {
        const CardFont *kf = nullptr;
        const CardGlyph *ga = card_pack_glyph(CardPack::Ko, 0xAC00, &kf), *gH = card_glyph(road, 'H');
        ok("text: Hangul as tall as a line, on its baseline",
           ga && kf && gH && ga->h > gH->h && ga->h <= road.ascent + road.descent && ga->y < 0 && ga->y + ga->h > 0 &&
               ga->y >= -road.ascent - 2);
        const std::vector<CardRun> r = card_line(road, u8"가A", 999, nullptr);
        ok("text: a line's runs each with its own font", r.size() == 2 && r[0].f == kf && r[1].f == &road);
    }
    {
        std::vector<uint8_t> latin, korean;
        m.road = "Teheran-ro";
        render_turn_card(m, &latin);
        m.road = u8"테헤란로";
        render_turn_card(m, &korean);
        ok("card: a Korean road name drawn in the road's colour", light(korean, 62, 32, 200, 54) > 40 && korean != latin);
    }

    /* Japanese and Chinese: each region's pack, by the line */
    card_pack_dir(WOC_FONTS);
    card_line(road, u8"さくら通り", 999, nullptr);
    ok("packs: kana map the Japanese one alone", only_mapped({CardPack::Ja}));
    ok("text: kana, kanji and 々 from it",
       points(card_line(road, u8"代々木公園 さくら通り", 999, nullptr)) ==
           std::vector<uint32_t>({0x4EE3, 0x3005, 0x6728, 0x516C, 0x5712, ' ', 0x3055, 0x304F, 0x3089, 0x901A, 0x308A}));
    {
        /* after kana, a line of kanji alone from the Japanese pack too */
        const std::vector<CardRun> r = card_line(road, u8"東名高速", 999, nullptr);
        const CardFont *jf = nullptr;
        card_pack_glyph(CardPack::Ja, 0x6771, &jf);
        ok("text: after a line with kana, kanji from the Japanese pack", r.size() == 4 && r[0].f == jf &&
                                                                         only_mapped({CardPack::Ja}));
    }
    card_pack_dir(WOC_FONTS);
    {
        const CardFont *sc = nullptr, *tc = nullptr;
        card_line(road, u8"长安街", 999, nullptr);
        ok("packs: simplified hanzi map the Simplified Chinese one alone", only_mapped({CardPack::ZhHans}));
        const std::vector<CardRun> s = card_line(road, u8"长安街", 999, nullptr);
        card_pack_glyph(CardPack::ZhHans, 0x957F, &sc);
        ok("text: simplified hanzi from it", points(s) == std::vector<uint32_t>({0x957F, 0x5B89, 0x8857}) && s[0].f == sc);
        const std::vector<CardRun> t = card_line(road, u8"忠孝東路", 999, nullptr);
        card_pack_glyph(CardPack::ZhHant, 0x6771, &tc);
        ok("text: traditional hanzi from the Traditional Chinese pack, all of the line", t.size() == 4 && tc &&
               t[0].f == tc && t[2].f == tc);
        const std::vector<CardRun> u = card_line(road, u8"中山北路", 999, nullptr);
        ok("text: then hanzi both have from the Traditional one", u.size() == 4 && u[0].f == tc);
    }
    ok("text: fullwidth ASCII as ASCII, CJK punctuation kept",
       points(card_line(road, u8"国道１号（東京）、", 999, nullptr)).size() == 9 &&
           points(card_line(road, u8"国道１号（東京）、", 999, nullptr))[2] == '1' &&
           points(card_line(road, u8"国道１号（東京）、", 999, nullptr))[4] == '(');

    /* Hebrew: right to left, numbers left to right, brackets mirrored */
    ok("text: Hebrew in display order, a number left to right",
       points(card_line(road, u8"שדרות 12", 999, nullptr)) ==
           std::vector<uint32_t>({'1', '2', ' ', 0x5EA, 0x5D5, 0x5E8, 0x5D3, 0x5E9}));
    ok("text: a number with a separator kept whole, brackets mirrored",
       points(card_line(road, u8"כביש 4/2 (צפון)", 999, nullptr)) ==
           std::vector<uint32_t>({'(', 0x5DF, 0x5D5, 0x5E4, 0x5E6, ')', ' ', '4', '/', '2', ' ', 0x5E9, 0x5D9, 0x5D1, 0x5DB}));
    ok("text: Latin in a Hebrew line left to right",
       points(card_line(road, u8"יציאה A1", 999, nullptr)) ==
           std::vector<uint32_t>({'A', '1', ' ', 0x5D4, 0x5D0, 0x5D9, 0x5E6, 0x5D9}));
    ok("text: Hebrew in a Latin line right to left",
       points(card_line(road, u8"Route 1 שדרה", 999, nullptr)) ==
           std::vector<uint32_t>({'R', 'o', 'u', 't', 'e', ' ', '1', ' ', 0x5D4, 0x5E8, 0x5D3, 0x5E9}));
    ok("text: Hebrew points dropped", points(card_line(road, u8"שָׁלוֹם", 999, nullptr)) ==
                                          std::vector<uint32_t>({0x5DD, 0x5D5, 0x5DC, 0x5E9}));
    {
        int w = 0, cut = 0;
        card_line(road, u8"שדרות רוטשילד תל אביב יפו", 999, &w);
        const std::vector<CardRun> r = card_line(road, u8"שדרות רוטשילד תל אביב יפו", 80, &cut);
        ok("text: a Hebrew line cut at its end, the ellipsis at its left",
           w > 80 && cut <= 80 && !r.empty() && r.front().g->cp == 0x2026 && r.back().g->cp == 0x5E9);
    }

    /* Arabic: joined, lam-alef as one, right to left */
    /* (shin initial, alef final; reh and ain alone: alef joins no letter after it) */
    ok("text: Arabic joined, in display order",
       points(card_line(road, u8"شارع", 999, nullptr)) == std::vector<uint32_t>({0xFEC9, 0xFEAD, 0xFE8E, 0xFEB7}));
    ok("text: lam-alef as one, a word's letters each as its place asks",
       points(card_line(road, u8"الملك", 999, nullptr)) == std::vector<uint32_t>({0xFEDA, 0xFEE0, 0xFEE4, 0xFEDF, 0xFE8D}) &&
           points(card_line(road, u8"سلام", 999, nullptr)) == std::vector<uint32_t>({0xFEE1, 0xFEFC, 0xFEB3}));
    ok("text: Persian letters, ZWNJ parting two",
       points(card_line(road, u8"پل", 999, nullptr)) == std::vector<uint32_t>({0xFEDE, 0xFB58}) &&
           points(card_line(road, u8"پ‌ل", 999, nullptr)) == std::vector<uint32_t>({0xFEDD, 0xFB56}));
    ok("text: an Arabic number and a European one after Arabic, left to right",
       points(card_line(road, u8"مخرج ٤١ و 41", 999, nullptr)) ==
           std::vector<uint32_t>({'4', '1', ' ', 0xFEED, ' ', 0x664, 0x661, ' ', 0xFE9D, 0xFEAE, 0xFEA8, 0xFEE3}));
    ok("text: Arabic vowels dropped", points(card_line(road, u8"شَارِع", 999, nullptr)) ==
                                         std::vector<uint32_t>({0xFEC9, 0xFEAD, 0xFE8E, 0xFEB7}));
    {
        int cut = 0;
        const std::vector<CardRun> r = card_line(road, u8"شارع الملك فهد بن عبد العزيز", 60, &cut);
        /* cut after بن's ب or earlier: the last letter kept is joined as a last one */
        bool last_free = !r.empty() && r.front().g->cp == 0x2026 && cut <= 60;
        for (size_t i = 1; i < r.size() && i < 2; i++) {
            const uint32_t cp = r[i].g->cp;
            last_free = last_free && cp != 0xFE91 && cp != 0xFE92 && cp != 0xFEDF && cp != 0xFEE0 && cp != 0xFED3;
        }
        ok("text: an Arabic line cut at its end, the letter before the ellipsis joined as a last one", last_free);
    }

    /* Thai: marks over their letter, a tone mark over a vowel raised */
    {
        const std::vector<CardRun> r = card_line(road, u8"ที่น้ำ", 999, nullptr);
        ok("text: Thai marks with no advance of their own",
           r.size() == 6 && r[1].g->adv16 == 0 && r[2].g->adv16 == 0 && r[1].x16 == r[2].x16 && r[1].x16 == r[0].x16 + r[0].g->adv16);
        ok("text: a Thai tone mark over a vowel raised above it, over SARA AM too",
           r.size() == 6 && r[1].dy == 0 && r[2].dy < 0 && r[2].dy + r[2].g->y + r[2].g->h < r[1].g->y &&
               r[4].dy < 0 && r[0].dy == 0);
        ok("text: a Thai tone mark alone not raised", card_line(road, u8"ป่า", 999, nullptr)[1].dy == 0);
        int full = 0;
        card_line(road, u8"ถนนสุขุมวิท ซอย 11", 999, &full);
        const std::vector<CardRun> c = card_line(road, u8"ถนนสุขุมวิท ซอย 11", full - 12, nullptr);
        ok("text: a Thai line cut before a letter, not before its mark",
           c.size() >= 2 && c.back().g->cp == 0x2026 && c[c.size() - 2].g->adv16 > 0 && c[c.size() - 2].g->cp != ' ');
    }
    ok("text: Georgian and Armenian from their packs",
       points(card_line(road, u8"რუსთაველი", 999, nullptr)) ==
               std::vector<uint32_t>({0x10E0, 0x10E3, 0x10E1, 0x10D7, 0x10D0, 0x10D5, 0x10D4, 0x10DA, 0x10D8}) &&
           points(card_line(road, u8"Մաշտոց", 999, nullptr)) ==
               std::vector<uint32_t>({0x544, 0x561, 0x577, 0x57F, 0x578, 0x581}));
    ok("text: an accent written apart and a joiner dropped",
       points(card_line(road, u8"Café a‍b", 999, nullptr)) ==
           std::vector<uint32_t>({'C', 'a', 'f', 'e', ' ', 'a', 'b'}));
    ok("text: ZWNJ at a line's start dropped, and in the distance's font",
       points(card_line(road, u8" ‌ abc", 999, nullptr)) == std::vector<uint32_t>({'a', 'b', 'c'}) &&
           points(card_line(dist, u8"200‌m", 999, nullptr)) == std::vector<uint32_t>({'2', '0', '0', 'm'}));
    ok("packs: each script's mapped once used",
       card_pack_mapped(CardPack::He) && card_pack_mapped(CardPack::Ar) && card_pack_mapped(CardPack::Th) &&
           card_pack_mapped(CardPack::Ka) && card_pack_mapped(CardPack::Hy));

    /* a pack missing or not one: tried once, its letters '?' */
    {
        const std::string dir = scratch_dir();
        card_pack_dir(dir);
        ok("packs: missing, a Korean road name as ?",
           points(card_line(road, u8"테헤란로", 999, nullptr)) == std::vector<uint32_t>({'?', '?', '?', '?'}) &&
               none_mapped());
        write_file(dir + "/card-ko.font", read_file(std::string(WOC_FONTS) + "/card-ko.font"));
        ok("packs: tried once, not again while the program runs",
           points(card_line(road, u8"테", 999, nullptr)) == std::vector<uint32_t>({'?'}) && none_mapped());
        card_pack_dir(dir);
        ok("packs: there at the next start, used", points(card_line(road, u8"테", 999, nullptr)) ==
                                                         std::vector<uint32_t>({0xD14C}));
        const std::string good = read_file(std::string(WOC_FONTS) + "/card-he.font");
        std::string bad = good;
        bad[0] = 'X';
        write_file(dir + "/card-he.font", bad);
        write_file(dir + "/card-ka.font", good.substr(0, good.size() - 1));
        std::string past = read_file(std::string(WOC_FONTS) + "/card-hy.font");
        /* every glyph's picture past the bits */
        uint32_t count;
        std::memcpy(&count, &past[12], 4);
        for (uint32_t i = 0; i < count; i++) {
            const uint32_t off = 0x7FFFFFF0;
            std::memcpy(&past[20 + i * 12 + 8], &off, 4);
        }
        write_file(dir + "/card-hy.font", past);
        write_file(dir + "/card-th.font", "");
        card_pack_dir(dir);
        ok("packs: one not a pack (its name, its size, its glyphs' pictures) as ?",
           points(card_line(road, u8"ש", 999, nullptr)) == std::vector<uint32_t>({'?'}) &&
               points(card_line(road, u8"რ", 999, nullptr)) == std::vector<uint32_t>({'?'}) &&
               points(card_line(road, u8"Մ", 999, nullptr)) == std::vector<uint32_t>({'?'}) &&
               points(card_line(road, u8"ก", 999, nullptr)) == std::vector<uint32_t>({'?'}) &&
               !card_pack_mapped(CardPack::He) && !card_pack_mapped(CardPack::Ka) && !card_pack_mapped(CardPack::Th));
        ok("packs: a Thai tone mark's ? where its pack is not one, not raised",
           card_line(road, u8"ที่", 999, nullptr).size() == 3 && card_line(road, u8"ที่", 999, nullptr)[2].dy == 0);
        m.road = u8"Մաշտոց ש რ ก";
        render_turn_card(m, &card);
        ok("packs: a card drawn with them all the same", !card.empty());
        for (const char *f : {"ko", "he", "ka", "hy", "th"})
            unlink((dir + "/card-" + f + ".font").c_str());
        rmdir(dir.c_str());
    }
    card_pack_dir(WOC_FONTS);
}

/* The rows and columns of a card w wide holding white text or arrow
 * (r > 240, opaque) in a rectangle: their extent, as x0, y0, x1, y1 (x1, y1
 * past the last); all 0 with none. */
static void white_box(const std::vector<uint8_t> &c, unsigned w, unsigned x0, unsigned y0, unsigned x1, unsigned y1,
                      unsigned box[4])
{
    box[0] = box[1] = ~0u;
    box[2] = box[3] = 0;
    for (unsigned y = y0; y < y1; y++)
        for (unsigned x = x0; x < x1; x++) {
            const uint8_t *p = &c[((size_t)y * w + x) * 4];
            if (p[0] > 240 && p[3] > 240) {
                box[0] = x < box[0] ? x : box[0];
                box[1] = y < box[1] ? y : box[1];
                box[2] = x + 1 > box[2] ? x + 1 : box[2];
                box[3] = y + 1 > box[3] ? y + 1 : box[3];
            }
        }
    if (box[2] == 0)
        box[0] = box[1] = 0;
}

/* The large card (over the map on the whole panel): 1.4 times the size,
 * drawn at it, its fonts the large ones, a pack's glyphs scaled to them. */
static void large_test()
{
    unsigned w = 0, h = 0;
    turn_card_size(false, true, 100, &w, &h);
    ok("large: 504 x 78", w == 504 && h == 78);
    turn_card_size(true, true, 100, &w, &h);
    ok("large: compact 504 x 48", w == 504 && h == 48);
    turn_card_size(true, false, 100, &w, &h);
    ok("its own size: compact 360 x 34", w == 360 && h == 34);
    ok("large fonts: 36 and 25 px, every glyph of the small ones",
       card_font_distance_large().px == 36 && card_font_road_large().px == 25 &&
           card_font_distance_large().count == card_font_distance().count &&
           card_font_road_large().count == card_font_road().count);

    Maneuver m;
    m.kind = Maneuver::Left;
    m.distance = "300 m";
    m.road = "Av. Paulista";
    m.remaining = "19 min";
    std::vector<uint8_t> small, large, compact;
    render_turn_card(m, &small, false);
    render_turn_card(m, &large, false, true);
    render_turn_card(m, &compact, true, true);
    ok("large: its pixels", large.size() == (size_t)504 * 78 * 4 && compact.size() == (size_t)504 * 48 * 4);
    /* the distance: white, right of the arrow, above the road's line */
    unsigned sb[4], lb[4];
    white_box(small, kTurnCardW, 62, 0, 200, 30, sb);
    white_box(large, kTurnCardLargeW, 87, 0, 280, 42, lb);
    const float kh = (float)(lb[3] - lb[1]) / (sb[3] - sb[1]), kw = (float)(lb[2] - lb[0]) / (sb[2] - sb[0]);
    ok("large: the distance about 1.4 times as tall and as wide", kh > 1.25f && kh < 1.55f && kw > 1.25f && kw < 1.55f);
    unsigned ab[4], sab[4];
    white_box(large, kTurnCardLargeW, 0, 0, 87, 78, ab);
    white_box(small, kTurnCardW, 0, 0, 62, 56, sab);
    const float ka = (float)(ab[3] - ab[1]) / (sab[3] - sab[1]);
    ok("large: the arrow about 1.4 times as tall", ka > 1.3f && ka < 1.5f);
    /* the time left white at the right end */
    unsigned tb[4];
    white_box(large, kTurnCardLargeW, 380, 0, 504, 42, tb);
    ok("large: the time left at the right, inside the card", tb[2] > 440 && tb[2] <= 504 - 12);
    unsigned cb[4];
    white_box(compact, kTurnCardLargeW, 0, 0, 504, 48, cb);
    ok("large compact: drawn, inside the card", cb[3] > cb[1] && cb[3] <= 48);
    /* a pack's glyph in the large road font: scaled to it */
    const std::vector<CardRun> ko = card_line(card_font_road_large(), u8"한국", 999, nullptr);
    const std::vector<CardRun> ko_small = card_line(card_font_road(), u8"한국", 999, nullptr);
    int wl = 0, ws = 0;
    card_line(card_font_road_large(), u8"한국", 999, &wl);
    card_line(card_font_road(), u8"한국", 999, &ws);
    ok("large: Korean from its pack, scaled 25/18", ko.size() == 2 && ko[0].f != &card_font_road_large() &&
                                                     ko[0].k > 1.38f && ko[0].k < 1.40f && ko_small[0].k == 1 &&
                                                     wl > ws * 13 / 10 && wl < ws * 3 / 2);
    ok("large: a Latin road in the large font, not scaled",
       card_line(card_font_road_large(), "Av. Paulista", 999, nullptr)[0].k == 1);

    TurnCardTheme theme;
    ok("themes: former names remain aliases for Minimal",
       turn_card_theme("original", &theme) && theme == TurnCardTheme::Original &&
           turn_card_theme("classic", &theme) && theme == TurnCardTheme::Minimal &&
           turn_card_theme("premium", &theme) && theme == TurnCardTheme::Minimal &&
           turn_card_theme("minimal", &theme) && theme == TurnCardTheme::Minimal &&
           !turn_card_theme("premium-bmw", &theme));
    std::vector<uint8_t> original, explicit_original, classic, premium, minimal, centre;
    render_turn_card(m, &original, true, true);
    render_turn_card(m, &explicit_original, true, true, 100, TurnCardTheme::Original);
    render_turn_card(m, &classic, true, true, 100, TurnCardTheme::Classic);
    render_turn_card(m, &premium, true, true, 100, TurnCardTheme::Premium);
    render_turn_card(m, &minimal, true, true, 100, TurnCardTheme::Minimal);
    ok("themes: original remains byte-for-byte the default", original == explicit_original);
    ok("themes: old full-panel names render the sole Minimal style",
       classic.size() == original.size() && premium.size() == original.size() && minimal.size() == original.size() &&
           classic != original && premium == classic && minimal == premium);
    std::vector<uint8_t> original_top, minimal_top;
    render_turn_card(m, &original_top, false, true, 100, TurnCardTheme::Original);
    render_turn_card(m, &minimal_top, false, true, 100, TurnCardTheme::Minimal);
    ok("themes: Minimal also treats the full-panel top card without changing geometry",
       minimal_top.size() == original_top.size() && minimal_top != original_top);
    render_turn_card(m, &centre, true, false, 100, TurnCardTheme::Premium);
    render_turn_card(m, &small, true, false, 100, TurnCardTheme::Original);
    ok("themes: centre compact card remains unchanged", centre == small);
    {
        for (const char *t : {"0 m", "250 m", "300 m", "0,3 km", "0.2 km", "1000 ft", "0.2 mi", "300 yd", "50\xc2\xa0m"})
            ok("near: a distance in metres", turn_card_metres(t) >= 0 && turn_card_metres(t) <= TurnNear::kDefaultM);
        for (const char *t : {"", "m", "250", "250 metros", "1.2.3 m"})
            ok("near: no distance it knows", turn_card_metres(t) < 0);
        ok("near: 1,2 km is 1200 m", std::fabs(turn_card_metres("1,2 km") - 1200) < 0.01);
        {
            TurnNear n;
            Maneuver a = m;
            a.kind = Maneuver::Right;
            a.road = "R. A";
            auto at = [&](const char *d, unsigned near_m) { a.distance = d; return n.update(a, near_m); };
            ok("near: by the distance the app sets", !at("400 m", 375) && at("350 m", 375));
            ok("near: braking for the turn keeps it", at("300 m", 150) && at("200 m", 150));
            ok("near: no distance at the turn keeps it", at("", 150));
            ok("near: the same turn far again", !at("350 m", 150));
            ok("near: a faster car reaches it from farther", at("350 m", 375));
            a.road = "R. B";
            ok("near: another turn starts afresh", !at("600 m", 375));
            a.kind = Maneuver::Straight;
            ok("near: never straight on", !at("50 m", 375));
        }
        Maneuver t = m;
        t.kind = Maneuver::Left;
        t.road = "Rua Augusta";
        t.remaining = "12 min";
        for (const bool compact : {false, true}) {
            const unsigned h = compact ? kTurnCardLargeCompactH : kTurnCardLargeH;
            /* under the arrow, clear of it, and on the outline's top edge */
            const size_t tile = ((size_t)(h - 8) * kTurnCardLargeW + (compact ? 10 : 14)) * 4, rim = (kTurnCardLargeW + 300) * 4;
            auto bright = [](const std::vector<uint8_t> &px, size_t at) { return px[at] == 76 && px[at + 1] == 213 && px[at + 2] == 255; };
            std::vector<uint8_t> px;
            render_turn_card(t, &px, compact, true, 100, TurnCardTheme::Minimal, true);
            ok("near: the arrow on a bright tile, the plate outlined", bright(px, tile) && bright(px, rim));
            render_turn_card(t, &px, compact, true, 100, TurnCardTheme::Minimal);
            ok("near: not from afar", !bright(px, tile) && !bright(px, rim));
            std::vector<uint8_t> near_original;
            render_turn_card(t, &near_original, compact, true, 100, TurnCardTheme::Original, true);
            ok("near: the original card stays as it was", !bright(near_original, tile) && !bright(near_original, rim));
        }
    }
    m.distance.clear();
    m.road = "R. Miguel Abras";
    m.remaining = "12 min";
    std::vector<uint8_t> road_only_top, road_only_compact;
    render_turn_card(m, &road_only_top, false, true, 100, TurnCardTheme::Minimal);
    render_turn_card(m, &road_only_compact, true, true, 100, TurnCardTheme::Minimal);
    unsigned top_line[4], empty_upper[4], compact_line[4];
    white_box(road_only_top, kTurnCardLargeW, 87, 0, 370, 78, top_line);
    white_box(road_only_top, kTurnCardLargeW, 81, 0, 370, 20, empty_upper);
    white_box(road_only_compact, kTurnCardLargeW, 53, 0, 270, 48, compact_line);
    ok("minimal top: a road without distance uses the middle line and leaves no blank row above it",
       top_line[2] > 300 && top_line[1] >= 20 && top_line[3] <= 62 && empty_upper[2] == 0);
    ok("minimal compact: a road without distance uses the width beside the arrow",
       compact_line[0] < 60 && compact_line[2] > 180);
    // With the larger font both names would be truncated to the same prefix.
    m.road = "R. Miguel Abrax";
    std::vector<uint8_t> last_letter;
    render_turn_card(m, &last_letter, true, true, 100, TurnCardTheme::Minimal);
    ok("minimal compact: the last letter fits alongside the time left", last_letter != road_only_compact);
    // Beside a distance, the time left stays and a long name is cut.
    auto minimal_compact = [&](const char *distance, const char *road, const char *left) {
        m.distance = distance;
        m.road = road;
        m.remaining = left;
        std::vector<uint8_t> px;
        render_turn_card(m, &px, true, true, 100, TurnCardTheme::Minimal);
        return px;
    };
    ok("minimal compact: a street name whole beside the distance and the time left",
       minimal_compact("1,2 km", "Rua Augusta", "12 min") != minimal_compact("1,2 km", "Rua Augustx", "12 min") &&
           minimal_compact("1,2 km", "Rua Augusta", "1 h 05") != minimal_compact("1,2 km", "Rua Augustx", "1 h 05"));
    ok("minimal compact: a long name is cut, the time left stays",
       minimal_compact("1,2 km", "Avenida Muito Comprida do Exemplo A", "12 min") ==
               minimal_compact("1,2 km", "Avenida Muito Comprida do Exemplo B", "12 min") &&
           minimal_compact("1,2 km", "Avenida Muito Comprida do Exemplo A", "12 min") !=
               minimal_compact("1,2 km", "Avenida Muito Comprida do Exemplo A", "13 min"));
    m.distance.clear();
    m.remaining = "12 min";
    m.road = u8"한국로";
    render_turn_card(m, &last_letter, false, true, 100, TurnCardTheme::Minimal);
    m.road = "???";
    render_turn_card(m, &centre, false, true, 100, TurnCardTheme::Minimal);
    ok("minimal top: a road without a distance still uses the Korean pack", last_letter != centre);
    m.distance = "300 m";
    m.road = u8"한국로";
    m.remaining.clear();
    std::vector<uint8_t> korean;
    render_turn_card(m, &korean, false, true);
    unsigned light_n = 0;
    for (unsigned y = 46; y < 76; y++)
        for (unsigned x = 87; x < 300; x++) {
            const uint8_t *p = &korean[((size_t)y * kTurnCardLargeW + x) * 4];
            light_n += p[0] > 150 && p[0] <= 240 && p[2] > p[0] && p[3] > 200;
        }
    ok("large: a Korean road name drawn on the road's line", light_n > 60);
}

int main()
{
    Maneuver::Kind k = Maneuver::None;
    ok("kinds by name", maneuver_kind("left", &k) && k == Maneuver::Left && maneuver_kind("uturn", &k) &&
                            k == Maneuver::UTurn && maneuver_kind("none", &k) && k == Maneuver::None &&
                            maneuver_kind("other", &k) && k == Maneuver::Other && maneuver_kind("keep_right", &k) &&
                            k == Maneuver::KeepRight && maneuver_kind("arrive_left", &k) && k == Maneuver::ArriveLeft &&
                            maneuver_kind("exit_left", &k) && k == Maneuver::ExitLeft &&
                            maneuver_kind("uturn_right", &k) && k == Maneuver::UTurnRight);
    ok("an unknown kind: refused", !maneuver_kind("sideways", &k) && !maneuver_kind("", &k));

    card_pack_dir(WOC_FONTS);
    const CardFont &road = card_font_road(), &dist = card_font_distance();
    int w = 0;
    ok("text: UTF-8, accents kept",
       points(card_line(road, "S\xC3\xA3o Jos\xC3\xA9 \xC3\x81rvore \xC4\x8C", 999, &w)) ==
           std::vector<uint32_t>({'S', 0xE3, 'o', ' ', 'J', 'o', 's', 0xE9, ' ', 0xC1, 'r', 'v', 'o', 'r', 'e', ' ', 0x10C}) &&
           w > 0);
    ok("text: Cyrillic in the road's font",
       points(card_line(road, "\xD0\x9C\xD0\xB8\xD1\x80", 999, nullptr)) == std::vector<uint32_t>({0x41C, 0x438, 0x440}));
    ok("text: a Vietnamese letter folded, an emoji and a stray byte as ?",
       points(card_line(road, "\xE1\xBA\xBF \xF0\x9F\x9A\x97 a\xC3", 999, nullptr)) ==
           std::vector<uint32_t>({'e', ' ', '?', ' ', 'a', '?'}));
    ok("text: the distance's font is ASCII: an accent as ?",
       points(card_line(dist, "2\xC2\xBD km", 999, nullptr)) == std::vector<uint32_t>({'2', '?', ' ', 'k', 'm'}));
    ok("text: spaces and controls as one space, none at the ends",
       points(card_line(road, "  a \t\n b  ", 999, nullptr)) == std::vector<uint32_t>({'a', ' ', 'b'}));
    int full = 0, cut = 0;
    card_line(road, "Avenida Longa Ficticia", 999, &full);
    const std::vector<CardRun> c100 = card_line(road, "Avenida Longa Ficticia", 100, &cut);
    ok("text: too wide, cut with an ellipsis within the room",
       full > 100 && cut <= 100 && cut > 60 && !c100.empty() && c100.back().g->cp == 0x2026 &&
           c100[c100.size() - 2].g->cp != ' ');
    int fit = 0;
    ok("text: one that fits is whole", points(card_line(road, "Av. Brasil", 999, &fit)).size() == 10 &&
                                           points(card_line(road, "Av. Brasil", fit, nullptr)).size() == 10);
    {
        int lw = 0;
        std::string long_road;
        for (int i = 0; i < 400; i++)
            long_road += i % 7 ? "Rua " : "\xED\x85\x8C ";
        const std::vector<CardRun> c = card_line(road, long_road, 200, &lw);
        ok("text: a road name of 1,600 bytes cut within the room",
           lw <= 200 && lw > 150 && !c.empty() && c.back().g->cp == 0x2026);
    }
    ok("text: nothing, no glyphs", card_line(road, "  ", 999, &w).empty() && w == 0);

    scripts_test();
    large_test();

    std::vector<uint8_t> none, left, right, far;
    Maneuver m;
    render_turn_card(m, &none);
    bool empty = none.size() == (size_t)kTurnCardW * kTurnCardH * 4;
    for (uint8_t b : none)
        empty = empty && b == 0;
    ok("no manoeuvre: a clear card", empty);

    m.kind = Maneuver::Left;
    m.distance = "200 m";
    m.road = "Av. Exemplo Comprida";
    render_turn_card(m, &left);
    ok("the plate: dark and nearly opaque in the middle, clear at the corners",
       at(left, 200, 30)[3] > 200 && at(left, 200, 30)[0] < 40 && at(left, 0, 0)[3] == 0 &&
           at(left, kTurnCardW - 1, kTurnCardH - 1)[3] == 0);
    ok("the arrow: white in the left square", white(left, 6, 4, 54, 52) > 150);
    ok("the distance and the road: text right of the arrow", white(left, 62, 7, 200, 28) > 100);
    m.kind = Maneuver::Right;
    render_turn_card(m, &right);
    ok("left and right: mirrored arrows",
       white(left, 6, 4, 18, 52) > 20 && white(left, 42, 4, 54, 52) == 0 && white(right, 42, 4, 54, 52) > 20 &&
           white(right, 6, 4, 18, 52) == 0);
    m.distance = "150 m";
    render_turn_card(m, &far);
    bool rows = true, changed = false;
    for (unsigned y = 0; y < kTurnCardH; y++)
        for (unsigned x = 0; x < kTurnCardW; x++)
            if (std::memcmp(at(right, x, y), at(far, x, y), 4)) {
                changed = true;
                rows = rows && y >= 7 && y < 28 && x >= 62;
            }
    ok("another distance: only the distance's rows change", changed && rows);
    std::vector<uint8_t> other;
    m.kind = Maneuver::Other;
    render_turn_card(m, &other);
    ok("an arrow not known: a dot in the middle of the square, no stroke",
       white(other, 22, 20, 38, 36) > 60 && white(other, 6, 42, 54, 52) == 0 && white(other, 6, 4, 54, 14) == 0 &&
           white(other, 62, 7, 200, 28) > 100);

    std::vector<uint8_t> keep, rb_right, rb_left, rb_back, flag, sharp;
    m.kind = Maneuver::KeepRight;
    render_turn_card(m, &keep);
    ok("keep right: the left branch grey, the head white on the right",
       grey(keep, 6, 4, 30, 30) > 20 && white(keep, 30, 4, 54, 20) > 40 && white(keep, 6, 4, 24, 20) == 0);
    m.kind = Maneuver::Roundabout;
    m.exit_deg = 90;
    render_turn_card(m, &rb_right);
    ok("roundabout, the first exit right: the ring's left grey, the arm and head right",
       grey(rb_right, 6, 14, 30, 44) > 20 && white(rb_right, 44, 22, 54, 36) > 15 && white(rb_right, 6, 22, 20, 36) == 0);
    m.exit_deg = -90;
    render_turn_card(m, &rb_left);
    ok("roundabout, the exit left: round anticlockwise by the right, the head left, the quarter left of the way in grey",
       white(rb_left, 6, 22, 16, 36) > 15 && white(rb_left, 45, 14, 54, 44) == 0 && grey(rb_left, 30, 14, 54, 44) < 10 &&
           grey(rb_left, 6, 30, 30, 44) > 20);
    m.exit_deg = 180;
    render_turn_card(m, &rb_back);
    ok("roundabout, back: all but round, the head down on the left of the way in",
       white(rb_back, 6, 36, 22, 52) > 15 && rb_back != rb_left);
    m.exit_deg = 0;
    m.kind = Maneuver::Arrive;
    render_turn_card(m, &flag);
    ok("arrive: a chequered flag", white(flag, 23, 10, 43, 25) > 60 && grey(flag, 23, 10, 43, 25) > 60);
    m.kind = Maneuver::SharpRight;
    render_turn_card(m, &sharp);
    ok("sharp right: up the left, the head down on the right",
       white(sharp, 12, 30, 26, 50) > 40 && white(sharp, 36, 26, 54, 46) > 25);

    /* the time left's segment: a divider, then the time left in bold */
    for (const char *left : {"12 min", "1 h 05", "23 h 59"}) {
        int lw = 0;
        card_line(dist, left, 999, &lw);
        const int end = (int)kTurnCardW - 12, div = end - lw - 12;
        const std::string is = std::string("time left ") + left + ": ";
        auto say = [&](const char *what, bool good) { ok((is + what).c_str(), good); };
        Maneuver a;
        a.kind = Maneuver::Left;
        a.distance = "200 m";
        a.road = "Avenida Muito Comprida do Exemplo Distante";
        std::vector<uint8_t> plain, eta, alone, low, low_long;
        render_turn_card(a, &plain);
        say("without it no segment, the road to the end",
            divider(plain, 200, 10, 348, 46) == 0 && light(plain, 300, 32, 348, 52) > 20);
        a.remaining = left;
        render_turn_card(a, &eta);
        say("a thin grey divider down the card's right part",
            divider(eta, div, 10, div + 1, 46) >= 30 && divider(eta, 62, 0, div, kTurnCardH) == 0);
        say("white bold in the middle of the segment's height",
            white(eta, end - lw, 18, end, 40) > 40 && white(eta, end - lw, 0, end, 16) == 0 &&
                light(eta, end - lw, 44, end, 52) == 0);
        say("the road ends before the divider", light(eta, 62, 32, div - 9, 52) > 60 && light(eta, div - 9, 32, div, 52) == 0);
        a.road.clear();
        render_turn_card(a, &alone);
        say("with the distance alone in the middle, the segment as it is",
            white(alone, 62, 18, 200, 40) > 60 && divider(alone, div, 10, div + 1, 46) >= 30 && white(alone, end - lw, 18, end, 40) > 40);
        a.road = "Rua Exemplo";
        render_turn_card(a, &low, true);
        say("compact: at the line's end, the road before the divider",
            divider(low, end - lw - 10, 7, end - lw - 9, 28) >= 15 && white(low, end - lw, 4, end, 27) > 30 &&
                light(low, 125, 4, end - lw - 20, 30) > 20);
        a.distance = "1.234,5 km";
        a.road = "Avenida Muito Comprida do Exemplo";
        render_turn_card(a, &low_long, true);
        say("compact: stays beside a long distance and name",
            divider(low_long, end - lw - 10, 7, end - lw - 9, 28) >= 15 && white(low_long, end - lw, 4, end, 27) > 30);
    }

    /* the compact card below the arrow: one line */
    m.kind = Maneuver::Left;
    m.distance = "200 m";
    m.road = "Rua Exemplo";
    std::vector<uint8_t> low, low_none;
    render_turn_card(m, &low, true);
    ok("compact: kTurnCardW x kTurnCardCompactH", low.size() == (size_t)kTurnCardW * kTurnCardCompactH * 4);
    ok("compact: the arrow smaller, in its left square",
       white(low, 6, 3, 34, 31) > 60 && white(low, 0, 0, 6, kTurnCardCompactH) == 0);
    ok("compact: the distance in bold right of the arrow", white(low, 42, 4, 120, 27) > 60);
    ok("compact: the road after the distance, on the same line", light(low, 125, 8, 348, 30) > 40);
    ok("compact: nothing written below the line", white(low, 36, 31, kTurnCardW, kTurnCardCompactH) == 0 &&
                                                        light(low, 36, 31, kTurnCardW, kTurnCardCompactH) == 0);
    m.distance.clear();
    std::vector<uint8_t> low_road;
    render_turn_card(m, &low_road, true);
    ok("compact: no distance, the road where the distance would start", light(low_road, 42, 8, 120, 30) > 40);
    m.kind = Maneuver::None;
    render_turn_card(m, &low_none, true);
    bool clear = low_none.size() == (size_t)kTurnCardW * kTurnCardCompactH * 4;
    for (uint8_t b : low_none)
        clear = clear && b == 0;
    ok("compact: no manoeuvre, no card", clear);

    {
        Maneuver m;
        m.kind = Maneuver::Right;
        m.distance = "300 m";
        m.road = "North Circular Road / Great Cambridge Road";
        m.remaining = "1 h 05";
        for (bool compact : {false, true}) {
            std::vector<uint8_t> original, px;
            render_turn_card(m, &original, compact);
            bool fits = true, same = true;
            for (unsigned pct = 75; pct <= 150; pct += 5) {
                const unsigned w = render_turn_card(m, &px, compact, false, pct);
                fits = fits && w * pct <= 450 * 100 && px.size() == (size_t)w * (compact ? 34 : 56) * 4;
                same = same && (pct > 125 || (w == 360 && px == original));
            }
            ok(compact ? "size: compact, 450 px wide at most on the map" : "size: 450 px wide at most on the map", fits);
            ok(compact ? "size: compact, the 100% card up to 125%" : "size: the 100% card up to 125%", same);
        }
    }

    /* the app's example over the navigation's, and its end (card_choice.h) */
    {
        CardChoice ch;
        Maneuver g, ex;
        g.kind = Maneuver::Right;
        g.distance = "300 m";
        ex.kind = Maneuver::Left;
        ex.distance = "200 m";
        ch.set_guided(g);
        ok("choice: the navigation's manoeuvre", ch.shown() == g && !ch.example());
        ch.set_example(ex, 1000);
        ok("choice: the app's example over it", ch.shown() == ex && ch.example());
        ok("choice: the example lasts its time", !ch.expire(1000 + CardChoice::kExampleMs - 1) && ch.shown() == ex);
        ok("choice: then ends on its own, the app's end or not, and the navigation's shows again",
           ch.expire(1000 + CardChoice::kExampleMs) && ch.shown() == g && !ch.expire(1000 + CardChoice::kExampleMs + 5000));
        ch.set_example(ex, 50000);
        ch.set_example(ex, 55000);
        ok("choice: another example starts its time again", !ch.expire(50000 + CardChoice::kExampleMs) && ch.example());
        ch.set_example(Maneuver(), 56000);
        ok("choice: the app's none ends it at once", !ch.example() && ch.shown() == g && !ch.expire(70000));
        g.distance = "100 m";
        ch.set_guided(g);
        ok("choice: the navigation's next one", ch.shown().distance == "100 m");
        ch.set_example(ex, 80000, true);
        ok("choice: automatic preview never replaces real guidance", ch.shown() == g && !ch.example());
        ch.set_guided(Maneuver());
        ch.set_example(ex, 81000, true);
        ch.set_example(ex, 82000, true);
        ok("choice: automatic preview refreshes while idle", ch.shown() == ex && !ch.expire(81000 + CardChoice::kExampleMs));
        ch.set_guided(g);
        ok("choice: navigation starting ends an automatic preview immediately", ch.shown() == g && !ch.example());
        ch.set_guided(Maneuver());
        ok("choice: a cancelled automatic preview never comes back", ch.shown().kind == Maneuver::None);
        ch.set_guiding(true);
        ch.set_example(ex, 83000, true);
        ok("choice: no automatic preview while the navigation guides between manoeuvres", !ch.example());
        ch.set_guiding(false);
        ch.set_example(ex, 83500, true);
        ok("choice: the navigation starting to guide ends an automatic preview", ch.set_guiding(true) && !ch.example());
        ch.set_guided(g);
        ch.set_example(ex, 84000);
        ch.set_guided(g);
        ok("choice: the explicit example button still overrides guidance", !ch.set_guiding(true) && ch.shown() == ex);
    }
    const std::string path = "/tmp/woc-turn-card-test-" + std::to_string(getpid()) + ".conf";
    unlink(path.c_str());
    unlink((path + ".size").c_str());
    {
        TurnCardSetting s("top", path);
        ok("size: default 100 percent", s.size_pct() == 100);
        ok("size: rejects invalid values", !s.set_size("74", 1000) && !s.set_size("155", 1000) && !s.set_size("101", 1000) &&
           !s.set_size("100x", 1000) && !s.set_size("-75", 1000) && s.size_pct() == 100);
        ok("size: accepts both ends", s.set_size("75", 1000) && s.size_pct() == 75 && s.set_size("150", 1400));
        s.tick(1500);
        ok("size: another step postpones persistence", TurnCardSetting("top", path).size_pct() == 100);
        s.tick(1899);
        ok("size: no write before the final idle deadline", access((path + ".size").c_str(), F_OK) != 0);
        s.tick(1900);
        TurnCardSetting restored("top", path);
        ok("size: survives restart without changing projection defaults", restored.size_pct() == 150 &&
           restored.mode() == TurnCardSetting::Top && restored.set_projection(true, false) && restored.mode() == TurnCardSetting::Off);
        ok("size: mode changes preserve it", s.set("bottom") && TurnCardSetting("top", path).size_pct() == 150);
        unlink(path.c_str());
        std::ofstream(path + ".size") << "999\n";
        ok("size: corrupt saved value uses 100 percent", TurnCardSetting("top", path).size_pct() == 100);
        unlink((path + ".size").c_str());
    }
    ok("no saved choice: the configuration's top, as shipped", TurnCardSetting("top", path).mode() == TurnCardSetting::Top);
    {
        TurnCardSetting s("top", path);
        s.set_size("150", 1000);
        s.set_size("100", 1100);
        s.tick(2000);
        ok("size: returning to the saved value avoids a write", access((path + ".size").c_str(), F_OK) != 0);
        s.set_size("125", 2100);
    }
    ok("size: orderly shutdown flushes the last pending choice", TurnCardSetting("top", path).size_pct() == 125);
    unlink((path + ".size").c_str());
    ok("no saved choice: the configuration's off", TurnCardSetting("off", path).mode() == TurnCardSetting::Off);
    {
        TurnCardSetting s("top", path);
        ok("no saved choice, Android Auto's map (its own turn card): off", s.set_projection(true, false) && s.mode() == TurnCardSetting::Off &&
                                                                         std::string(s.name()) == "off");
        ok("no saved choice, CarPlay's map again: the configuration's top", s.set_projection(false, false) && s.mode() == TurnCardSetting::Top);
        ok("no change of map: nothing changes", !s.set_projection(false, false));
    }
    ok("the configuration's bottom and top",
       TurnCardSetting("bottom", path).mode() == TurnCardSetting::Bottom &&
           TurnCardSetting("top", path).mode() == TurnCardSetting::Top);
    ok("the configuration's other values: off", TurnCardSetting("1", path).mode() == TurnCardSetting::Off);
    {
        TurnCardSetting s("top", path);
        ok("no layout: no phone option or saved change", !s.offers_phone() && !s.set("phone") && !s.phone());
        s.set_projection(false, true);
        ok("phone on CarPlay: no overlay", s.offers_phone() && s.set("phone") && s.phone() && std::string(s.name()) == "off");
    }
    {
        TurnCardSetting s("top", path);
        ok("after a restart: use the configured position until the layout is declared",
           s.mode() == TurnCardSetting::Top && s.set_projection(false, true) && s.phone() && s.mode() == TurnCardSetting::Off);
        s.set_projection(true, true);
        ok("Android Auto keeps its default even with a CarPlay layout", !s.offers_phone() && !s.set("phone") && s.mode() == TurnCardSetting::Off);
        ok("a position on Android Auto", s.set("bottom") && s.mode() == TurnCardSetting::Bottom);
    }
    {
        TurnCardSetting s("top", path);
        ok("the position on Android Auto survives", !s.set_projection(true, true) && s.mode() == TurnCardSetting::Bottom);
        ok("CarPlay still uses the phone", s.set_projection(false, true) && s.phone());
        ok("if the layout goes away the overlay works", s.set_projection(false, false) && !s.phone() && s.mode() == TurnCardSetting::Bottom);
        ok("select Off while on CarPlay", s.set_projection(false, true) && s.phone() && s.set("off") && !s.phone());
    }
    {
        TurnCardSetting s("top", path);
        s.set_projection(false, true);
        ok("Off is distinct from the phone after a restart", !s.phone() && s.mode() == TurnCardSetting::Off);
        ok("select a position on CarPlay", s.set("phone") && s.set("top") && !s.phone() && s.mode() == TurnCardSetting::Top);
    }
    {
        TurnCardSetting s("off", path);
        ok("the app's bottom", s.set("bottom") && s.mode() == TurnCardSetting::Bottom &&
                                   std::string(s.name()) == "bottom");
        ok("another choice: refused, nothing changed", !s.set("middle") && !s.set("") &&
                                                           s.mode() == TurnCardSetting::Bottom);
    }
    ok("after a restart: still bottom, over the configuration's off",
       TurnCardSetting("off", path).mode() == TurnCardSetting::Bottom);
    {
        TurnCardSetting s("top", path);
        ok("a saved choice over Android Auto's map too", !s.set_projection(true, false) && s.mode() == TurnCardSetting::Bottom);
    }
    {
        TurnCardSetting s("bottom", path);
        ok("the app's off", s.set("off") && s.mode() == TurnCardSetting::Off);
    }
    ok("after a restart: off, over the configuration's top", TurnCardSetting("top", path).mode() == TurnCardSetting::Off);
    {
        TurnCardSetting s("top", path);
        ok("the app's band", s.set("band") && s.mode() == TurnCardSetting::Band && std::string(s.name()) == "band");
        std::ifstream f(path);
        std::string first;
        ok("band: an earlier version reads bottom", std::getline(f, first) && first == "turn_card = bottom");
    }
    ok("after a restart: still band", TurnCardSetting("top", path).mode() == TurnCardSetting::Band);
    {
        TurnCardSetting s("top", path);
        s.set_projection(false, true);
        ok("band survives the phone's card", s.set("phone") && s.phone());
    }
    {
        TurnCardSetting s("top", path);
        s.set_projection(false, true);
        ok("the phone's card gone: band again", s.phone() && s.set_projection(false, false) && s.mode() == TurnCardSetting::Band);
        ok("from band to top", s.set("top") && TurnCardSetting("off", path).mode() == TurnCardSetting::Top);
    }
    ok("the configuration's band", TurnCardSetting("band", path + ".none").mode() == TurnCardSetting::Band);
    std::ofstream(path) << "turn_card = sideways\n";
    ok("a saved value that is none of them: off", TurnCardSetting("top", path).mode() == TurnCardSetting::Off);
    std::ofstream(path) << "garbage\n";
    ok("a state file without the setting: off", TurnCardSetting("top", path).mode() == TurnCardSetting::Off);
    unlink(path.c_str());

    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
