// xsource: KeyValues / VMT parser tests (P4 stage 4). Synthetic text in the
// repository; optional sweep over every VMT in a Half-Life 2 install when
// XS_HL2_DIR is set (no Valve content is committed).
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

#include "xsource/keyvalues.hpp"
#include "xsource/vmt.hpp"
#include "xsource/vpk.hpp"

namespace {

int g_fail = 0;
#define CHECK(cond, msg)                                        \
  do {                                                          \
    if (!(cond)) {                                              \
      std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, msg); \
      g_fail++;                                                 \
    }                                                           \
  } while (0)

const char* kLightmapped = R"(
// comment line
LightmappedGeneric
{
    "$basetexture"  "brick/brickwall014b"   // trailing comment
    "$surfaceprop"  "brick"
    "$bumpmap"      "brick/brickwall014b_normal" [$X360]
    "$envmap"       "env_cubemap"
    "%keywords"     "tf_extra"
    "$quote"        "say \"hi\"\tend"
    "$texpath"      "cable\\new_cable_lit"
    Proxies
    {
        TextureScroll
        {
            "texturescrollvar"  "$texture2transform"
            "texturescrollrate" "0.5"
        }
    }
}
)";

const char* kPatch = R"(
patch
{
    include "materials/brick/base.vmt"
    replace
    {
        "$basetexture" "brick/other"
    }
}
)";

}  // namespace

int main() {
  // --- KeyValues core ---------------------------------------------------
  {
    std::vector<xs::kv::Node> nodes;
    std::string err;
    CHECK(xs::kv::Parse("\"a\" \"1\"  b 2  c { d \"e f\" }", nodes, &err), "simple document");
    CHECK(nodes.size() == 3, "three top-level entries");
    CHECK(nodes[0].key == "a" && nodes[0].value == "1", "quoted key/value");
    CHECK(nodes[1].key == "b" && nodes[1].value == "2", "unquoted key/value");
    CHECK(nodes[2].isBlock && nodes[2].children.size() == 1, "block with one child");
    CHECK(nodes[2].children[0].value == "e f", "quoted value keeps spaces");

    // end of file closes open blocks (engine behaviour; see keyvalues.cpp)
    CHECK(xs::kv::Parse("\"a\" { \"b\" \"c\"", nodes, &err) && nodes.size() == 1 &&
              nodes[0].children.size() == 1,
          "block closed by end of file");
    CHECK(!xs::kv::Parse("\"a\" { } }", nodes, &err), "extra close brace rejected");
    CHECK(!xs::kv::Parse("\"a\" \"b", nodes, &err), "unterminated string rejected");
    CHECK(!xs::kv::Parse("}", nodes, &err), "stray close brace rejected");
    CHECK(!xs::kv::Parse("\"orphan\"", nodes, &err), "key without value rejected");

    CHECK(xs::kv::Find(nodes, "x") == nullptr, "find on empty result");
    std::vector<xs::kv::Node> one;
    xs::kv::Parse("\"KeyName\" \"v\"", one, nullptr);
    CHECK(xs::kv::Find(one, "keyname") != nullptr, "find is case-insensitive");
  }

  // --- VMT: shader, parameters, proxies skipped ---------------------------
  {
    xs::vmt::Material m;
    std::string err;
    CHECK(xs::vmt::Parse(kLightmapped, m, &err), "lightmapped VMT parses");
    CHECK(m.shader == "LightmappedGeneric", "shader name kept");
    CHECK(m.Get("$basetexture") == "brick/brickwall014b", "basetexture value");
    CHECK(m.Get("$BaseTexture") == "brick/brickwall014b", "parameter lookup is case-insensitive");
    CHECK(m.Get("$surfaceprop") == "brick", "surfaceprop");
    CHECK(m.Get("$bumpmap") == "brick/brickwall014b_normal", "tag [$X360] ignored");
    CHECK(m.Get("$quote") == "say \"hi\"\\tend", "only \\\" escapes; \\t stays literal");
    CHECK(m.Get("$texpath") == "cable\\new_cable_lit", "backslash path separator kept");
    CHECK(m.hasProxies, "proxies block detected");
    CHECK(!m.Has("texturescrollvar"), "proxy internals not copied to params");
    CHECK(!m.isPatch, "not a patch");
    CHECK(m.Get("$missing", "dflt") == "dflt", "default for missing key");
  }

  // --- VMT: patch with include and replace --------------------------------
  {
    xs::vmt::Material m;
    std::string err;
    CHECK(xs::vmt::Parse(kPatch, m, &err), "patch VMT parses");
    CHECK(m.isPatch && m.patchInclude == "materials/brick/base.vmt", "patch include path");
    CHECK(m.Get("$basetexture") == "brick/other", "replace block provides parameters");
    xs::vmt::Material bad;
    CHECK(!xs::vmt::Parse("patch { include \"x.vmt\" }", bad, &err),
          "patch without replace rejected");
    CHECK(!xs::vmt::Parse("A { } B { }", bad, &err), "two shader blocks rejected");
  }

  // --- optional: every VMT in a Half-Life 2 install -----------------------
  if (const char* hl2 = std::getenv("XS_HL2_DIR")) {
    xs::vpk::Archive misc;
    std::string err;
    if (!misc.Open(std::string(hl2) + "/hl2_misc_dir.vpk", &err)) {
      std::printf("FAIL open misc VPK: %s\n", err.c_str());
      g_fail++;
    } else {
      int total = 0, failed = 0;
      std::map<std::string, int> shaders;
      for (const std::string& name : misc.List()) {
        if (name.size() < 4 || name.compare(name.size() - 4, 4, ".vmt") != 0) continue;
        std::vector<uint8_t> data;
        if (!misc.Read(name, data, &err)) {
          failed++;
          continue;
        }
        total++;
        xs::vmt::Material m;
        std::string text(data.begin(), data.end());
        if (!xs::vmt::Parse(text, m, &err)) {
          if (failed < 5) std::printf("  parse fail %s: %s\n", name.c_str(), err.c_str());
          failed++;
        } else {
          shaders[m.shader]++;
        }
      }
      std::printf("VMT corpus: %d files, %d failed\n", total, failed);
      for (const auto& kv : shaders) std::printf("  shader %-24s %d\n", kv.first.c_str(), kv.second);
      CHECK(total > 1000, "corpus has thousands of VMT files");
      CHECK(failed == 0, "every VMT in the corpus parses");
    }
  } else {
    std::printf("note: VMT corpus sweep skipped (set XS_HL2_DIR)\n");
  }

  std::printf(g_fail == 0 ? "PASSED\n" : "FAILED (%d)\n", g_fail);
  return g_fail == 0 ? 0 : 1;
}
