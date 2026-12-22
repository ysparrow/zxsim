// Standalone check of CRT settings / display profile JSON (no SDL): build with the command in the comment of the
// report; stubs below replace platform/Paths.
#include <cstdio>
#include <string>
#include "platform/Paths.h"
#include "settings/DisplayProfiles.h"
namespace zx::paths {
std::string prefDir() { return "./"; }
bool readFile(const std::string&, Bytes&) { return false; }
bool writeFile(const std::string&, const void*, size_t) { return true; }
}
using namespace zx;
static int fails = 0;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL line %d: %s\n", __LINE__, #c); ++fails; } } while (0)
int main() {
    DisplayProfileLibrary lib;
    DisplayLook look(CRTSettings::make(Preset::Worn), false, false, true);
    lib.add("My TV", look);
    CHECK(lib.validate("my tv").error == DisplayProfileLibrary::NameError::Duplicate);
    CHECK(lib.validate("  pal tv ").error == DisplayProfileLibrary::NameError::Reserved);
    CHECK(lib.validate("").error == DisplayProfileLibrary::NameError::Empty);
    CHECK(lib.validate(std::string(61, 'x')).error == DisplayProfileLibrary::NameError::TooLong);
    CHECK(lib.uniqueName("My TV") == "My TV 2");
    CHECK(!lib.isModified(look));
    DisplayLook l2 = look; l2.crt.noise = 0.5f;
    CHECK(lib.isModified(l2));
    CHECK(lib.title(lib.profiles[0], l2) == "My TV (modified)");
    std::string text = profilesToText(lib, {lib.profiles[0].id, ""});
    ActiveProfiles active;
    DisplayProfileLibrary back = profilesFromText(text, active);
    CHECK(back.profiles.size() == 1 && active.spectrum == lib.profiles[0].id && back.profiles[0].id == lib.profiles[0].id);
    CHECK(back.profiles[0].look.matches(look));
    CHECK(back.profiles[0].look.crt.preset == Preset::Custom);
    // export / import
    DisplayProfileFile f; f.name = "X"; f.look = look;
    DisplayProfileFile g;
    CHECK(DisplayProfileFile::decode(f.encoded(), g).empty() && g.name == "X" && g.look.matches(look));
    CHECK(!DisplayProfileFile::decode("{\"format\":\"nope\"}", g).empty());
    CHECK(!DisplayProfileFile::decode("{\"format\":\"zxsim-display-profile\",\"version\":2}", g).empty());
    // tolerant decoding + clamping (a Mac-style file with missing keys and out-of-range values)
    CHECK(DisplayProfileFile::decode("{\"format\":\"zxsim-display-profile\",\"name\":\"T\",\"look\":{\"crt\":{\"bloom\":9,\"maskType\":2,\"preset\":\"pal\"}}}", g).empty());
    CHECK(g.look.crt.bloom == 1.0f && g.look.crt.maskType == MaskType::Shadow && g.look.crt.preset == Preset::Custom && g.look.crt.curvature == 0.04f);
    std::printf(fails ? "FAILED\n" : "profile_check OK\n");
    return fails;
}
