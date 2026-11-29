#include "../src/ffvr_input.hpp"
#include "../src/ffvr_input_win32.hpp"
#include "../src/ffvr_input_settings.hpp"
#include "../src/ffvr_resolution.hpp"
#include <cstdio>
#include <cstdlib>
#include <limits>
using namespace ffvr::input;
namespace {
unsigned checks = 0;
void Check(bool ok, const char *message) {
    ++checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}
bool Empty(const Desired &desired) {
    for (bool key : desired.keys)
        if (key)
            return false;
    return !desired.leftMouse && !desired.rightMouse && !desired.middleMouse && !desired.recenter &&
           !desired.toggleContext && desired.turnRadians == 0 && desired.wheel == 0 && desired.mouseX == 0 &&
           desired.mouseY == 0;
}
Sample Active() {
    Sample out;
    out.focused = out.sessionActive = out.trackingValid = true;
    return out;
}
Settings Config() {
    Settings out;
    out.bindings = Bindings::WasdTemplate();
    out.bindings.jump = 32;
    out.bindings.crouch = 'C';
    out.bindings.reload = 'R';
    out.bindings.use = 'E';
    out.bindings.inventory = 'I';
    out.bindings.melee = 'V';
    out.bindings.squadAttack = '1';
    out.bindings.squadDefend = '2';
    out.bindings.squadFollow = '3';
    out.bindings.map = 'M';
    return out;
}
} // namespace
int main() {
    Settings settings = Config();
    Sample sample = Active();
    Mapper mapper;
    Check(Empty(mapper.Update(sample, settings, Context::Gameplay, 0)), "neutral startup");
    sample.leftY = 1;
    sample.rightTrigger = 1;
    auto out = mapper.Update(sample, settings, Context::Gameplay, 10);
    Check(out.keys['W'] && out.leftMouse, "move and fire");
    sample.focused = false;
    Check(Empty(mapper.Update(sample, settings, Context::Gameplay, 20)), "focus loss releases every action");
    sample.focused = true;
    Check(Empty(mapper.Update(sample, settings, Context::Gameplay, 30)),
          "focus return blocks already held controls");
    sample = Active();
    mapper.Update(sample, settings, Context::Gameplay, 40);
    sample.rightTrigger = 0.56f;
    Check(mapper.Update(sample, settings, Context::Gameplay, 50).leftMouse, "trigger press threshold");
    sample.rightTrigger = 0.45f;
    Check(mapper.Update(sample, settings, Context::Gameplay, 60).leftMouse, "trigger hysteresis");
    sample.rightTrigger = 0.3f;
    Check(!mapper.Update(sample, settings, Context::Gameplay, 70).leftMouse, "trigger release threshold");
    sample.rightTrigger = 1;
    sample.trackingValid = false;
    Check(Empty(mapper.Update(sample, settings, Context::Gameplay, 80)), "tracking loss releases");
    sample.trackingValid = true;
    Check(Empty(mapper.Update(sample, settings, Context::Gameplay, 90)),
          "tracking reacquisition neutral rearm");

    mapper.Reset();
    sample = Active();
    mapper.Update(sample, settings, Context::Gameplay, 0);
    sample.buttons = A;
    Check(mapper.Update(sample, settings, Context::Gameplay, 10).keys[32], "jump starts pulse");
    sample.buttons = 0;
    Check(mapper.Update(sample, settings, Context::Gameplay, 20).keys[32],
          "short tap survives one game input poll");
    Check(!mapper.Update(sample, settings, Context::Gameplay, 90).keys[32], "jump pulse ends");
    sample.buttons = A;
    Check(!mapper.Update(sample, settings, Context::Menu, 100).keys[Enter],
          "held gameplay button cannot confirm new menu");
    sample.buttons = 0;
    mapper.Update(sample, settings, Context::Menu, 110);
    sample.buttons = A;
    Check(mapper.Update(sample, settings, Context::Menu, 120).keys[Enter], "fresh menu confirm");
    sample.buttons = 0;
    sample.leftY = 1;
    Check(mapper.Update(sample, settings, Context::Menu, 130).keys[Up], "menu direction pulse");
    Check(!mapper.Update(sample, settings, Context::Menu, 210).keys[Up],
          "menu direction releases between repeats");
    Check(mapper.Update(sample, settings, Context::Menu, 480).keys[Up], "menu direction repeats");

    mapper.Reset();
    sample = Active();
    mapper.Update(sample, settings, Context::Gameplay, 0);
    sample.rightX = 1;
    Check(std::fabs(mapper.Update(sample, settings, Context::Gameplay, 10).turnRadians -
                    settings.snapRadians) < 1e-5f,
          "one snap turn");
    Check(mapper.Update(sample, settings, Context::Gameplay, 20).turnRadians == 0,
          "held stick cannot repeat snap");
    sample.rightX = 0;
    mapper.Update(sample, settings, Context::Gameplay, 30);
    sample.rightX = -1;
    Check(mapper.Update(sample, settings, Context::Gameplay, 40).turnRadians < 0,
          "negative snap after neutral");
    sample.rightX = 1;
    settings.snapRadians = 0;
    Check(std::fabs(mapper.Update(sample, settings, Context::Gameplay, 1040).turnRadians - 0.1f) < 1e-5f,
          "smooth turn clamps long polling gap");
    settings.snapRadians = 0.523598776f;
    sample.rightX = 0;
    sample.leftY = 1;
    sample.movementYawValid = true;
    sample.movementYaw = 1.570796327f;
    out = mapper.Update(sample, settings, Context::Gameplay, 1050);
    Check(out.keys['D'] && !out.keys['W'], "head relative move uses validated relative yaw");
    sample.leftY = 0;
    sample.buttons = Menu;
    sample.rightTrigger = 1;
    out = mapper.Update(sample, settings, Context::Gameplay, 1060);
    Check(out.keys[ffvr::input::Escape] && !out.leftMouse && !out.keys['W'],
          "pause request suppresses gameplay output");
    Check(!mapper.Update(sample, settings, Context::Gameplay, 1160).leftMouse,
          "held fire does not leak after pause pulse");

    mapper.Reset();
    sample = Active();
    mapper.Update(sample, settings, Context::Gameplay, 0);
    sample.buttons = A;
    mapper.Update(sample, settings, Context::Gameplay, 10);
    sample.leftGrip = 1;
    out = mapper.Update(sample, settings, Context::Gameplay, 20);
    Check(!out.keys['1'] && !out.keys[32], "squad modifier blocks an already held face button");
    sample.buttons = 0;
    mapper.Update(sample, settings, Context::Gameplay, 30);
    sample.buttons = A;
    out = mapper.Update(sample, settings, Context::Gameplay, 40);
    Check(out.keys['1'] && !out.keys[32], "squad attack does not also jump");
    sample.rightTrigger = 1;
    out = mapper.Update(sample, settings, Context::Gameplay, 50);
    Check(out.keys['V'] && !out.leftMouse, "squad modifier melee does not fire");
    sample.leftGrip = 0;
    out = mapper.Update(sample, settings, Context::Gameplay, 60);
    Check(!out.leftMouse && !out.keys['V'], "held melee trigger cannot fire on modifier release");
    sample.buttons = RightThumb;
    Check(!mapper.Update(sample, settings, Context::Gameplay, 70).recenter,
          "recenter waits for release to distinguish chord");
    Check(!mapper.Update(sample, settings, Context::Gameplay, 80).recenter, "recenter once per press");
    sample.buttons = 0;
    Check(mapper.Update(sample, settings, Context::Gameplay, 90).recenter,
          "single right-thumb release recenters");

    mapper.Reset();
    sample = Active();
    mapper.Update(sample, settings, Context::Menu, 0);
    sample.buttons = LeftThumb | RightThumb;
    sample.rightTrigger = 1;
    sample.leftY = 1;
    Check(Empty(mapper.Update(sample, settings, Context::Menu, 10)),
          "context chord suppresses menu click and motion");
    Check(Empty(mapper.Update(sample, settings, Context::Menu, 709)),
          "context chord has deliberate hold threshold");
    out = mapper.Update(sample, settings, Context::Menu, 710);
    Check(out.toggleContext && !out.recenter && !out.leftMouse && !out.keys[Enter],
          "controller-only context toggle without recenter or confirm");
    Check(Empty(mapper.Update(sample, settings, Context::Menu, 800)), "held chord toggles only once");
    sample.buttons = RightThumb;
    Check(Empty(mapper.Update(sample, settings, Context::Menu, 900)),
          "partly released chord remains consumed");
    sample.buttons = 0;
    Check(Empty(mapper.Update(sample, settings, Context::Menu, 910)),
          "chord release cannot recenter or leak held trigger");
    sample = Active();
    mapper.Update(sample, settings, Context::Menu, 920);
    sample.buttons = LeftThumb | RightThumb;
    mapper.Update(sample, settings, Context::Menu, 930);
    sample.focused = false;
    Check(Empty(mapper.Update(sample, settings, Context::Menu, 1500)), "focus loss cancels chord");
    sample.focused = true;
    Check(Empty(mapper.Update(sample, settings, Context::Menu, 1700)),
          "focus return with chord held requires neutral");
    mapper.Reset();
    sample = Active();
    mapper.Update(sample, settings, Context::Gameplay, 0xfffffff0u);
    sample.buttons = LeftThumb | RightThumb;
    mapper.Update(sample, settings, Context::Gameplay, 0xfffffff8u);
    Check(mapper.Update(sample, settings, Context::Gameplay, 0x300u).toggleContext,
          "context hold works across tick wrap");

    mapper.Reset();
    sample = Active();
    mapper.Update(sample, settings, Context::Gameplay, 0);
    sample.leftY = 1;
    sample.rightTrigger = 1;
    Check(mapper.Update(sample, settings, Context::Gameplay, 10).leftMouse, "tracked right trigger fires");
    sample.rightTracked = false;
    sample.rightTrigger = 0;
    out = mapper.Update(sample, settings, Context::Gameplay, 20);
    Check(!out.leftMouse && out.keys['W'],
          "one lost controller releases own output while valid hand can move");
    sample.rightTracked = true;
    sample.rightTrigger = 1;
    Check(!mapper.Update(sample, settings, Context::Gameplay, 30).leftMouse,
          "right trigger held on reacquisition requires release");
    sample.rightTrigger = 0;
    mapper.Update(sample, settings, Context::Gameplay, 40);
    sample.rightTrigger = 1;
    Check(mapper.Update(sample, settings, Context::Gameplay, 50).leftMouse,
          "neutral right controller rearms independently");
    sample.buttons = X;
    sample.leftTracked = false;
    Check(!mapper.Update(sample, settings, Context::Gameplay, 60).keys['E'],
          "lost left controller cannot use");
    sample.leftTracked = true;
    Check(!mapper.Update(sample, settings, Context::Gameplay, 70).keys['E'],
          "left face button held on reacquisition blocked");
    sample.buttons = 0;
    sample.leftY = 0;
    mapper.Update(sample, settings, Context::Gameplay, 80);
    sample.buttons = X;
    Check(mapper.Update(sample, settings, Context::Gameplay, 90).keys['E'],
          "left controller neutral rearms use action");
    sample.buttons = 0;
    sample.leftTracked = false;
    sample.rightTrigger = 0;
    mapper.Update(sample, settings, Context::Gameplay, 100);
    sample.buttons = A;
    Check(mapper.Update(sample, settings, Context::Gameplay, 110).keys[32],
          "valid right hand can jump while left lost");
    Check(!mapper.Update(sample, settings, Context::Gameplay, 200).keys[32],
          "other lost hand cannot restart right jump pulse");
    sample.buttons = RightThumb;
    mapper.Update(sample, settings, Context::Gameplay, 210);
    sample.buttons = 0;
    Check(mapper.Update(sample, settings, Context::Gameplay, 220).recenter,
          "valid right hand recenters independently of lost left");

    mapper.Reset();
    sample = Active();
    mapper.Update(sample, settings, Context::Gameplay, 0);
    sample.rightY = 1;
    Check(mapper.Update(sample, settings, Context::Gameplay, 10).wheel == 1, "weapon wheel detent");
    Check(mapper.Update(sample, settings, Context::Gameplay, 20).wheel == 0,
          "held weapon stick cannot repeat");
    sample.rightGrip = 1;
    Check(mapper.Update(sample, settings, Context::Gameplay, 21).middleMouse,
          "inventory uses middle mouse from PC manual");
    sample.trackingValid = false;
    Check(!mapper.Update(sample, settings, Context::Gameplay, 22).middleMouse,
          "inventory releases on lost tracking");
    sample = Active();
    mapper.Update(sample, settings, Context::Gameplay, 23);
    settings.bindings.inventoryMouse = false;
    sample.rightGrip = 1;
    Check(mapper.Update(sample, settings, Context::Gameplay, 24).keys['I'],
          "custom inventory keyboard mapping");
    sample.rightGrip = 0;
    settings.bindings.inventoryMouse = true;
    sample.leftX = std::numeric_limits<float>::quiet_NaN();
    Check(Empty(mapper.Update(sample, settings, Context::Gameplay, 30)),
          "invalid controller sample releases");
    sample = Active();
    sample.buttons = A;
    Check(Empty(mapper.Update(sample, settings, Context::Gameplay, 40)),
          "invalid sample recovery requires neutral");
    sample = Active();
    mapper.Update(sample, settings, Context::Gameplay, 50);
    settings.deadzone = std::numeric_limits<float>::quiet_NaN();
    sample.leftY = 1;
    Check(mapper.Update(sample, settings, Context::Gameplay, 60).keys['W'],
          "invalid setting uses bounded fallback");

    mapper.Reset();
    sample = Active();
    mapper.Update(sample, settings, Context::Gameplay, 0xfffffff0u);
    sample.buttons = A;
    Check(mapper.Update(sample, settings, Context::Gameplay, 0xfffffff8u).keys[32], "pulse before tick wrap");
    Check(!mapper.Update(sample, settings, Context::Gameplay, 0x60u).keys[32], "pulse ends across tick wrap");
    mapper.Reset();
    sample = Active();
    settings = Config();
    mapper.Update(sample, settings, Context::Gameplay, 0);
    sample.rightX = .95f;
    sample.rightY = .8f;
    out = mapper.Update(sample, settings, Context::Gameplay, 20);
    Check(!out.wheel && !out.turnRadians, "diagonal stick cannot select weapon and snap simultaneously");
    sample.rightX = 0;
    sample.rightY = 1;
    out = mapper.Update(sample, settings, Context::Gameplay, 40);
    Check(out.wheel == 1 && !out.turnRadians, "deliberate vertical stick selects weapon without turning");
    sample.rightX = 1;
    sample.rightY = 0;
    out = mapper.Update(sample, settings, Context::Gameplay, 60);
    Check(!out.wheel && out.turnRadians > 0, "horizontal stick turns without selecting weapon");
    mapper.Reset();
    sample = Active();
    settings = Config();
    settings.weaponReady = true;
    mapper.Update(sample, settings, Context::Gameplay, 0);
    sample.rightGrip = 1;
    sample.rightX = .9f;
    sample.rightY = .4f;
    sample.rightTrigger = 1;
    sample.leftY = 1;
    out = mapper.Update(sample, settings, Context::Gameplay, 20);
    Check(out.inventoryActive && out.middleMouse && out.inventoryX > .8f && !out.turnRadians && !out.wheel &&
              !out.leftMouse && !out.rightMouse && !out.keys['W'],
          "inventory owns the stick and suppresses fire, ready and movement");
    sample.rightX = sample.rightY = 0;
    out = mapper.Update(sample, settings, Context::Gameplay, 25);
    Check(out.inventoryX > .8f, "inventory retains selection after stick returns to neutral");
    sample.rightGrip = 0;
    sample.rightX = 1;
    out = mapper.Update(sample, settings, Context::Gameplay, 30);
    Check(!out.turnRadians && !out.wheel, "closing inventory requires neutral before a stick turn");
    sample = Active();
    out = mapper.Update(sample, settings, Context::Gameplay, 40);
    Check(!out.inventoryActive && out.rightMouse,
          "release grip closes wheel and restores native weapon ready");
    sample.focused = false;
    Check(Empty(mapper.Update(sample, settings, Context::Gameplay, 60)),
          "weapon ready cannot bypass focus guard");
    Check(!Win32Sink::Focused(0), "zero PID cannot inject");
    {
        Win32Sink sink;
        Desired empty;
        Check(sink.Apply(empty, 0), "empty release without target emits no input");
    }
    Check(ParseKey(L" w ") == 'W' && ParseKey(L"space") == VK_SPACE, "human readable key names");
    Check(ParseKey(L"1") == '1' && ParseKey(L"0x31") == '1' && ParseKey(L"49") == '1',
          "digit key and numeric VK");
    Check(ParseKey(L"none") == 0 && ParseKey(L"0") == 0 && ParseKey(L"F12") == VK_F12,
          "disabled and function keys");
    Check(ParseKey(L"invalid", 'R') == 'R' && ParseKey(L"0x100", 'R') == 'R',
          "invalid keys retain existing binding");
    wchar_t tempDirectory[MAX_PATH]{}, tempProfile[MAX_PATH]{};
    Check(GetTempPathW(MAX_PATH, tempDirectory) != 0 &&
              GetTempFileNameW(tempDirectory, L"ffi", 0, tempProfile) != 0,
          "temporary profile available");
    WritePrivateProfileStringW(L"Input", L"Context", L"Gameplay", tempProfile);
    WritePrivateProfileStringW(L"Input", L"BindingTemplate", L"UnverifiedWASD", tempProfile);
    WritePrivateProfileStringW(L"Input", L"JumpKey", L"Space", tempProfile);
    WritePrivateProfileStringW(L"Input", L"SquadAttackKey", L"1", tempProfile);
    WritePrivateProfileStringW(L"Input", L"Deadzone", L"nan", tempProfile);
    WritePrivateProfileStringW(L"Input", L"TurnMode", L"Smooth", tempProfile);
    const auto profile = LoadProfile(tempProfile);
    Check(profile.context == Context::Gameplay && profile.settings.bindings.forward == 'W',
          "explicit template and context load");
    Check(profile.settings.bindings.jump == VK_SPACE && profile.settings.bindings.squadAttack == '1',
          "game binding load");
    Check(profile.settings.deadzone == 0.2f && profile.settings.snapRadians == 0 &&
              profile.yawCountsPerRadian == 0,
          "bounded fallback and uncalibrated turn disabled");
    DeleteFileW(tempProfile);
    std::string config =
        "; Resolution 900x900\r\nWindow 1\r\nResolution 3840x2160 ; keep\r\nTextureResolution 0\r\n";
    std::size_t begin = 0, end = 0;
    Check(ffvr::resolution::Locate(config, begin, end) && config.substr(begin, end - begin) == "3840x2160",
          "resolution parser ignores comments and TextureResolution");
    FILE *resolutionFile = _wfopen(tempProfile, L"wb");
    Check(resolutionFile != nullptr, "temporary resolution file");
    std::fwrite(config.data(), 1, config.size(), resolutionFile);
    std::fclose(resolutionFile);
    const auto journal = std::wstring(tempProfile) + L".lease";
    {
        ffvr::resolution::Lease lease;
        Check(lease.Begin(tempProfile, L"1280x720", journal),
              "apply actual game resolution in a reversible lease");
        std::string current;
        Check(ffvr::resolution::Replace(tempProfile, "", "1280x720", &current) && current == "1280x720",
              "leased resolution was actually written");
        Check(lease.Restore(), "restore leased resolution");
        Check(ffvr::resolution::Replace(tempProfile, "3840x2160", "3840x2160", &current) &&
                  current == "3840x2160",
              "original resolution restored");
    }
    {
        ffvr::resolution::Lease lease;
        Check(lease.Begin(tempProfile, L"1280x720", journal), "second resolution lease");
        ffvr::resolution::Replace(tempProfile, "1280x720", "1600x900");
        Check(lease.Restore(), "respect intervening user resolution change");
        std::string current;
        ffvr::resolution::Replace(tempProfile, "1600x900", "1600x900", &current);
        Check(current == "1600x900", "user edit survives lease release");
    }
    Check(!ffvr::resolution::Locate(config + "Resolution 800x600\n", begin, end),
          "ambiguous resolution keys rejected");
    Check(!ffvr::resolution::Locate(std::string("R\0e\0s\0", 6), begin, end),
          "UTF16 configuration rejected without modification");
    WritePrivateProfileStringW(L"ResolutionLease", L"Path", tempProfile, journal.c_str());
    WritePrivateProfileStringW(L"ResolutionLease", L"Before", L"3840x2160", journal.c_str());
    WritePrivateProfileStringW(L"ResolutionLease", L"Applied", L"1600x900", journal.c_str());
    {
        ffvr::resolution::Lease lease;
        Check(lease.Begin(tempProfile, L"Game settings", journal),
              "recover native resolution after an interrupted launch");
        std::string current;
        ffvr::resolution::Replace(tempProfile, "3840x2160", "3840x2160", &current);
        Check(current == "3840x2160" && GetFileAttributesW(journal.c_str()) == INVALID_FILE_ATTRIBUTES,
              "recovery restores original value and clears journal");
    }
    DeleteFileW(tempProfile);
    DeleteFileW(journal.c_str());
    std::printf("Input checks passed: %u\n", checks);
}
