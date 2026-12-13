// xsource: HudLayout.res / clientscheme reader tests (the vgui coordinate and
// condition semantics). A synthetic install is constructed under the working
// directory; the real HL2 sweep runs when XS_HL2_DIR is set.
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <string>

#include "xsource/platform_ui.hpp"
#include "xsource/source_fs.hpp"

namespace fs = std::filesystem;

namespace {

int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

bool Near(float a, float b) {
  return std::fabs(a - b) < 0.01f;
}

const char* kHudLayout =
    "HudLayout\n"
    "{\n"
    "  HudAmmo [!$DECK]\n"
    "  {\n"
    "    \"fieldName\" \"HudAmmo\"\n"
    "    \"xpos\" \"r150\"\n"
    "    \"ypos\" \"432\"\n"
    "    \"wide\" \"136\"\n"
    "    \"tall\" \"36\"\n"
    "    \"digit2_xpos\" \"98\"\n"
    "  }\n"
    "  HudAmmo [$DECK]\n"
    "  {\n"
    "    \"fieldName\" \"HudAmmo\"\n"
    "    \"xpos\" \"r160\"\n"
    "    \"ypos\" \"426\"\n"
    "    \"wide\" \"152\"\n"
    "    \"tall\" \"42\"\n"
    "  }\n"
    "  HudWide [$WIN32]\n"
    "  {\n"
    "    \"fieldName\" \"HudWide\"\n"
    "    \"xpos\" \"0\"\n"
    "    \"ypos\" \"0\"\n"
    "    \"wide\" \"f10\" [$WIN32]\n"
    "    \"wide\" \"f60\" [$X360]\n"
    "    \"tall\" \"46\"\n"
    "  }\n"
    "  HudChain\n"
    "  {\n"
    "    \"fieldName\" \"HudChain\"\n"
    "    \"xpos\" \"c-30+r20\"\n"
    "    \"ypos\" \"c-30\"\n"
    "    \"wide\" \"p0.5\"\n"
    "    \"tall\" \"o0.5\"\n"
    "  }\n"
    "  HudHidden\n"
    "  {\n"
    "    \"fieldName\" \"HudHidden\"\n"
    "    \"visible\" \"0\"\n"
    "  }\n"
    "  HudChild\n"
    "  {\n"
    "    \"fieldName\" \"HudChild\"\n"
    "    \"xpos\" \"0\"\n"
    "    \"ypos\" \"0\"\n"
    "    Inner\n"
    "    {\n"
    "      \"xpos\" \"16\"\n"
    "    }\n"
    "  }\n"
    "}\n";

const char* kClientScheme =
    "Scheme\n"
    "{\n"
    "  Colors\n"
    "  {\n"
    "  }\n"
    "  BaseSettings\n"
    "  {\n"
    "    \"FgColor\" \"255 220 0 100\"\n"
    "    \"BgColor\" \"0 0 0 76\"\n"
    "  }\n"
    "  Fonts\n"
    "  {\n"
    // the first entry whose yres range holds the screen height wins; the
    // last block (no yres) is the always-candidate proportional fallback
    "    MenuLarge\n"
    "    {\n"
    "      \"1\" { \"name\" \"Verdana\" \"tall\" \"24\" \"yres\" \"1 1080\" }\n"
    "      \"2\" { \"name\" \"Verdana\" \"tall\" \"11\" }\n"
    "    }\n"
    "    HudNumbersGlow\n"
    "    {\n"
    "      \"1\" { \"name\" \"HalfLife2\" \"tall\" \"32\" \"blur\" \"4\" "
    "\"scanlines\" \"2\" \"additive\" \"1\" \"custom\" \"1\" }\n"
    "    }\n"
    "    BigGlyphs\n"
    "    {\n"
    "      \"1\" { \"name\" \"Verdana\" \"tall\" \"100\" }\n"
    "    }\n"
    "    PlatformFont\n"
    "    {\n"
    "      \"1\" { \"name\" \"Courier\" [$LINUX] \"tall\" \"13\" }\n"
    "      \"1\" { \"name\" \"Lucida Console\" [!$LINUX] \"tall\" \"12\" }\n"
    "    }\n"
    "  }\n"
    "}\n";

const char* kGameInfo =
    "\"GameInfo\"\n"
    "{\n\tFileSystem\n\t{\n\t\tSearchPaths\n\t\t{\n"
    "\t\t\tgame\t\t|gameinfo_path|.\n"
    "\t\t}\n\t}\n}\n";

void WriteText(const fs::path& p, const std::string& text) {
  fs::create_directories(p.parent_path());
  std::ofstream(p, std::ios::binary) << text;
}

}  // namespace

int main() {
  // --- ParseHudCoord: the engine prefixes ---------------------------------
  {
    const xs::ui::HudRect p = xs::ui::ParseHudCoord("16");
    CHECK(p.valid && p.mode == 0 && p.value == 16.f, "plain digits scaled");
    CHECK(p.fraction == 16.f, "plain fraction mirrors the token");
  }
  {
    const xs::ui::HudRect r = xs::ui::ParseHudCoord("r150");
    CHECK(r.valid && r.terms.size() == 1, "r token: one term");
    CHECK(r.terms[0].anchor == 'r' && r.terms[0].prop == 0 && r.terms[0].value == 150.f,
          "r = right-anchored plain digits");
  }
  {
    const xs::ui::HudRect c = xs::ui::ParseHudCoord("c-250");
    CHECK(c.valid && c.terms.size() == 1, "c-250: one term");
    CHECK(c.terms[0].anchor == 'c' && c.terms[0].value == -250.f,
          "c = centre with a negative delta");
  }
  {
    const xs::ui::HudRect ch = xs::ui::ParseHudCoord("c-30+r20");
    CHECK(ch.valid && ch.terms.size() == 2, "chained expression: two terms");
    CHECK(ch.terms[0].anchor == 'c' && ch.terms[0].value == -30.f &&
              ch.terms[1].anchor == 'r' && ch.terms[1].value == 20.f &&
              ch.terms[1].oper == '+',
          "the second term keeps its anchor and combines by '+'");
  }
  {
    const xs::ui::HudRect f = xs::ui::ParseHudCoord("f10");
    CHECK(f.valid && f.mode == 'f' && f.value == 10.f, "f mode with the digits");
    const xs::ui::HudRect p = xs::ui::ParseHudCoord("p0.5");
    CHECK(p.valid && p.mode == 'p' && p.value == 0.f && p.fraction == 0.5f,
          "p mode: atoi(0.5)=0 digits, the 0.5 share");
    const xs::ui::HudRect o = xs::ui::ParseHudCoord("o2.5");
    CHECK(o.valid && o.mode == 'o' && o.value == 2.f && o.fraction == 2.5f,
          "o mode: the sibling multiplier");
  }

  // --- ResolveElement over a synthetic scheme ------------------------------
  {
    xs::ui::HudScheme s;
    xs::ui::HudElement e;
    e.name = "HudAmmo";
    e.x = xs::ui::ParseHudCoord("r150");
    e.y = xs::ui::ParseHudCoord("432");
    e.wide = xs::ui::ParseHudCoord("136");
    e.tall = xs::ui::ParseHudCoord("36");
    s.elements["hudammo"] = e;

    float pos[2], size[2];
    // 1280x720: scale = 720/480 = 1.5
    CHECK(xs::ui::ResolveElement(s, "HudAmmo", 1280, 720, pos, size), "panel resolves");
    CHECK(Near(pos[0], 1280.f - 150.f * 1.5f), "r150 = right edge - scaled");
    CHECK(Near(pos[1], 432.f * 1.5f), "plain ypos scales");
    CHECK(Near(size[0], 136.f * 1.5f) && Near(size[1], 36.f * 1.5f),
          "plain wide/tall scale");
    // 800x480 (scale 1): the same digits stay raw
    CHECK(xs::ui::ResolveElement(s, "HudAmmo", 800, 480, pos, size), "panel resolves 480");
    CHECK(Near(pos[0], 800.f - 150.f) && Near(size[0], 136.f),
          "scale 1 leaves the base design intact");
  }
  {
    // full width minus scaled: f10 at 1280x720 = 1280 - 15
    xs::ui::HudScheme s;
    xs::ui::HudElement e;
    e.name = "X";
    e.x = xs::ui::ParseHudCoord("0");
    e.y = xs::ui::ParseHudCoord("0");
    e.wide = xs::ui::ParseHudCoord("f10");
    e.tall = xs::ui::ParseHudCoord("36");
    s.elements["x"] = e;
    float pos[2], size[2];
    CHECK(xs::ui::ResolveElement(s, "X", 1280, 720, pos, size), "f resolves");
    CHECK(Near(size[0], 1280.f - 10.f * 1.5f), "f10 = full - scaled digits");
    // share of the parent
    e.wide = xs::ui::ParseHudCoord("p0.5");
    s.elements["x"] = e;
    CHECK(xs::ui::ResolveElement(s, "X", 1280, 720, pos, size), "p resolves");
    CHECK(Near(size[0], (1280.f - 0.f) * 0.5f), "p0.5 = half the parent");
    // share of the panel's own vgui default size (64x24)
    e.wide = xs::ui::ParseHudCoord("s2");
    s.elements["x"] = e;
    CHECK(xs::ui::ResolveElement(s, "X", 1280, 720, pos, size), "s resolves");
    CHECK(Near(size[0], 64.f * 2.f), "s2 doubles the fresh panel's default wide");
    // sibling borrowing: tall "o3" with wide "100" -> tall = 100*scaled*3
    xs::ui::HudScheme b;
    xs::ui::HudElement eb;
    eb.name = "B";
    eb.wide = xs::ui::ParseHudCoord("100");
    eb.tall = xs::ui::ParseHudCoord("o3");
    b.elements["b"] = eb;
    CHECK(xs::ui::ResolveElement(b, "B", 1280, 720, pos, size), "o resolves");
    CHECK(Near(size[1], 100.f * 1.5f * 3.f), "tall borrows the wide digits");
  }
  {
    // the anchored chain at the engine's arithmetic
    xs::ui::HudScheme s;
    xs::ui::HudElement e;
    e.name = "C";
    e.x = xs::ui::ParseHudCoord("c-30+r20");
    e.y = xs::ui::ParseHudCoord("0");
    e.wide = xs::ui::ParseHudCoord("10");
    e.tall = xs::ui::ParseHudCoord("10");
    s.elements["c"] = e;
    float pos[2], size[2];
    // scale 2 (960 tall): c-30 -> 480 - 60 = 420; +r20 -> +(960 - 40) = +920
    CHECK(xs::ui::ResolveElement(s, "C", 1280, 960, pos, size), "chain resolves");
    CHECK(Near(pos[0], (640.f - 30.f * 2.f) + (1280.f - 20.f * 2.f)), "chain terms add");
  }

  // --- file loading: the [$NAME] guard and BaseSettings colors -------------
  {
    const fs::path root = fs::absolute("xs_ui_test_root");
    fs::remove_all(root);
    WriteText(root / "game" / "gameinfo.txt", kGameInfo);
    WriteText(root / "game" / "scripts" / "HudLayout.res", kHudLayout);
    WriteText(root / "game" / "resource" / "clientscheme.res", kClientScheme);
    WriteText(root / "game" / "resource" / "SourceSchemeBase.res", kClientScheme);
    // dummy TTFs for the family -> file mapping
    WriteText(root / "game" / "resource" / "dejavusans.ttf", "ttf");
    WriteText(root / "game" / "resource" / "halflife2.ttf", "ttf");
    WriteText(root / "game" / "resource" / "myfont.ttf", "ttf");

    xs::source::GameFileSystem f;
    std::string err;
    CHECK(f.OpenGame((root / "game").string(), &err), (std::string("fs opens: ") + err).c_str());

    xs::ui::HudScheme s;
    CHECK(xs::ui::LoadHudScheme(f, s, &err), "LoadHudScheme works");

    // PC: the $DECK block doesn't pass; the [!$DECK] variant wins
    CHECK(s.colors.count("fgcolor") == 1, "BaseSettings FgColor collected");
    float pos[2] = {0, 0}, size[2] = {0, 0};
    CHECK(xs::ui::ResolveElement(s, "HudAmmo", 1280, 720, pos, size), "HudAmmo resolves");
    CHECK(Near(pos[1], 432.f * 1.5f), "the [!$DECK] block is the picked one");
    // in the Deck scheme the guarded variant wins instead
    s.elements.clear();
    s.defines.insert("$DECK");
    CHECK(xs::ui::LoadHudScheme(f, s, &err), "reload for the deck scheme");
    CHECK(xs::ui::ResolveElement(s, "HudAmmo", 1280, 720, pos, size), "deck HudAmmo resolves");
    CHECK(Near(pos[1], 426.f * 1.5f), "the [$DECK] block is the picked one");

    // per-key guards: f10 [$WIN32] wins on PC over f60 [$X360] (which never passes)
    CHECK(s.elements.count("hudwide") == 1, "HudWide present");
    CHECK(xs::ui::ResolveElement(s, "HudWide", 1280, 720, pos, size), "HudWide resolves");
    CHECK(Near(size[0], 1280.f - 10.f * 1.5f), "f10 [$WIN32] picked in one pass");

    // invisible panels drop out
    CHECK(!xs::ui::ResolveElement(s, "HudHidden", 1280, 720, pos, size), "visible 0 skipped");
    // nested blocks are kept for the later sub-control work
    if (s.elements.count("hudchild")) {
      CHECK(s.elements["hudchild"].children.count("inner") == 1, "child block kept");
    } else {
      CHECK(false, "HudChild loaded");
    }
  }

  // --- scheme fonts: the yres pick, the proportional growth, the glow ------
  {
    const fs::path root = fs::absolute("xs_ui_test_root");
    xs::source::GameFileSystem f;
    std::string err;
    CHECK(f.OpenGame((root / "game").string(), &err), "fs reopens for fonts");

    xs::ui::HudScheme s;
    CHECK(xs::ui::LoadHudScheme(f, s, &err), "LoadHudScheme for fonts");
    CHECK(s.fonts.size() == 4, "four scheme fonts collected");

    xs::ui::HudFont fnt;
    // 720 sits inside the "1 1080" window: the yres entry wins and never grows
    CHECK(xs::ui::ResolveSchemeFont(s, "MenuLarge", 720, true, fnt), "MenuLarge at 720");
    CHECK(fnt.family == "Verdana" && fnt.tall == 24 && fnt.yresMin == 1 && fnt.yresMax == 1080,
          "the yres entry wins raw (no proportional scaling)");
    CHECK(xs::ui::ResolveSchemeFont(s, "MenuLarge", 480, true, fnt), "MenuLarge at 480");
    CHECK(fnt.tall == 24, "the base design resolution picks the same entry");
    // above the window: the no-yres fallback grows with the resolution
    CHECK(xs::ui::ResolveSchemeFont(s, "MenuLarge", 1200, true, fnt), "MenuLarge at 1200");
    CHECK(fnt.tall == 11 * 1200 / 480, "the no-yres entry scales (11 * 2.5 = 27)");

    // the glow digits: the cosmetics travel with the font and grow too
    CHECK(xs::ui::ResolveSchemeFont(s, "HudNumbersGlow", 720, false, fnt), "glow at 720");
    CHECK(fnt.family == "HalfLife2" && fnt.tall == 32 && fnt.blur == 4 &&
              fnt.scanlines == 2 && fnt.additive && fnt.custom,
          "blur/scanlines/additive/custom parse");
    CHECK(xs::ui::ResolveSchemeFont(s, "hudnumbersglow", 960, true, fnt), "glow at 960");
    CHECK(fnt.tall == 64 && fnt.blur == 8 && fnt.scanlines == 4,
          "the glow grows with the resolution");

    // the engine caps a proportional tall at 127
    CHECK(xs::ui::ResolveSchemeFont(s, "BigGlyphs", 960, true, fnt), "big at 960");
    CHECK(fnt.tall == 127, "the tall clips at the engine's 127");

    // the same-index variants split by platform: [$LINUX] passes here
    CHECK(xs::ui::ResolveSchemeFont(s, "PlatformFont", 480, false, fnt), "platform font");
    CHECK(fnt.family == "Courier" && fnt.tall == 13, "the [$LINUX] leaf is the passing one");

    // lookups are case-insensitive; unknown names fail
    CHECK(xs::ui::ResolveSchemeFont(s, "MENULARGE", 720, true, fnt),
          "the scheme font lookup is case-insensitive");
    CHECK(!xs::ui::ResolveSchemeFont(s, "NoSuchFont", 720, true, fnt),
          "an unknown scheme font fails");

    // family -> the game's TTF file
    std::string file;
    CHECK(xs::ui::FindSchemeFontFile(f, "Verdana", file) && file == "dejavusans.ttf",
          "Verdana maps to the shipped dejavusans.ttf");
    CHECK(xs::ui::FindSchemeFontFile(f, "HalfLife2", file) && file == "halflife2.ttf",
          "HalfLife2 keeps its own ttf");
    CHECK(xs::ui::FindSchemeFontFile(f, "MyFont", file) && file == "myfont.ttf",
          "a direct <family>.ttf matches first");
    CHECK(xs::ui::FindSchemeFontFile(f, "Tahoma Bold", file) && file == "dejavusans.ttf",
          "spaces fold away before the mapping");
    // a fresh install without the resource fonts finds nothing
    const fs::path bare = fs::absolute("xs_ui_test_bare");
    fs::remove_all(bare);
    WriteText(bare / "game" / "gameinfo.txt", kGameInfo);
    xs::source::GameFileSystem f2;
    CHECK(f2.OpenGame((bare / "game").string(), &err), "the bare fs opens");
    CHECK(!xs::ui::FindSchemeFontFile(f2, "HalfLife2", file) && file.empty(),
          "no fonts -> false with an empty name");
  }

  if (const char* hl2 = std::getenv("XS_HL2_DIR"); hl2 && *hl2) {
    xs::source::GameFileSystem f;
    if (f.OpenGame(hl2)) {
      xs::ui::HudScheme s;
      std::string err;
      if (xs::ui::LoadHudScheme(f, s, &err)) {
        float pos[2], size[2];
        CHECK(xs::ui::ResolveElement(s, "HudAmmo", 1280, 720, pos, size),
              "real HudAmmo resolves at 1280x720");
        CHECK(Near(pos[0], 1280.f - 150.f * 1.5f), "the real r150 lands at the right");
        CHECK(s.colors.count("fgcolor") == 1, "the real scheme has FgColor");

        // the real scheme's fonts: the [$LINUX] MenuLarge (Verdana 24, yres
        // 1..1080) and the glow digit pair of the HUD
        xs::ui::HudFont fnt;
        CHECK(xs::ui::ResolveSchemeFont(s, "MenuLarge", 720, true, fnt) &&
                  fnt.family == "Verdana" && fnt.tall == 24,
              "real MenuLarge = Verdana 24");
        CHECK(xs::ui::ResolveSchemeFont(s, "HudNumbersGlow", 720, false, fnt) &&
                  fnt.tall == 32 && fnt.blur == 4 && fnt.scanlines == 2 && fnt.additive,
              "real HudNumbersGlow = HalfLife2 32 + glow");
        std::string file;
        CHECK(xs::ui::FindSchemeFontFile(f, "Verdana", file) && file == "dejavusans.ttf",
              "real Verdana -> dejavusans.ttf");
        CHECK(xs::ui::FindSchemeFontFile(f, "HalfLife2", file) && file == "halflife2.ttf",
              "real HalfLife2 -> halflife2.ttf");
      }
    }
  }

  if (g_fail == 0) std::printf("platform_ui tests passed\n");
  return g_fail ? 1 : 0;
}
