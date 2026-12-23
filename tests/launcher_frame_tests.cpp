// The launcher window's renderer choice, fallback, recovery file, frame pacing, VSync and telemetry, ported from
// Dragon's Crown Pro PC: pure logic, virtual clocks and source wiring. No window, no SDL video, no graphics device.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "frame_pacer.h"
#include "launcher_renderer.h"
#include "settings.h"

namespace fs = std::filesystem;
using namespace osl;

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(condition)                                                                   \
    do {                                                                                   \
        ++g_checks;                                                                        \
        if (!(condition)) {                                                                \
            ++g_failures;                                                                  \
            std::printf("FAILED %s:%d: %s\n", __FILE__, __LINE__, #condition);             \
        }                                                                                  \
    } while (0)

bool Contains(const std::string& text, const std::string& part) {
    return text.find(part) != std::string::npos;
}

std::string ReadAll(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
    std::erase(text, '\r');
    return text;
}

std::string Between(const std::string& text, const std::string& from, const std::string& to) {
    const size_t begin = text.find(from);
    if (begin == std::string::npos) {
        return {};
    }
    const size_t end = text.find(to, begin + from.size());
    return text.substr(begin, end == std::string::npos ? std::string::npos : end - begin);
}

// ---- launcher renderer ----

struct ScriptedRenderers {
    std::vector<std::string> events;
    std::vector<std::string> failing;
    RendererStage stage = RendererStage::kCreate;

    std::optional<RendererFailure> Open(std::string_view name) {
        events.push_back("open:" + std::string(name));
        for (const std::string& bad : failing) {
            if (bad == name) {
                return RendererFailure{stage, "scripted failure of " + AttemptLabel(name)};
            }
        }
        return std::nullopt;
    }
    void Discard() { events.push_back("discard"); }

    RendererSelection Select(std::string_view requested, bool windows) {
        return SelectLauncherRenderer(requested, windows, [this](std::string_view name) { return Open(name); },
                                      [this] { Discard(); });
    }
};

void TestRendererValues() {
    CHECK(ParseLauncherRenderer("auto", true) && ParseLauncherRenderer("auto", false));
    CHECK(ParseLauncherRenderer("software", true) && ParseLauncherRenderer("software", false));
    CHECK(ParseLauncherRenderer("direct3d11", true));
    CHECK(!ParseLauncherRenderer("direct3d11", false));
    for (const char* invalid : {"", "Software", "AUTO", "d3d11", "vulkan", "opengl", "software ", "--launcher"}) {
        CHECK(!ParseLauncherRenderer(invalid, true));
        CHECK(!ParseLauncherRenderer(invalid, false));
    }
}

void TestRendererOrder() {
    const auto windows = LauncherRendererOrder(true);
    CHECK(windows.size() == 2 && windows[0] == "direct3d11" && windows[1] == "software");
    const auto linux_order = LauncherRendererOrder(false);
    CHECK(linux_order.size() == 2 && linux_order[0].empty() && linux_order[1] == "software");
    CHECK(LauncherRendererOrder(true, "auto") == windows && LauncherRendererOrder(false, "auto") == linux_order);

    const auto software = LauncherRendererOrder(true, "software");
    CHECK(software.size() == 1 && software[0] == "software");
    CHECK(LauncherRendererOrder(false, "software") == software);
    const auto direct3d11 = LauncherRendererOrder(true, "direct3d11");
    CHECK(direct3d11.size() == 1 && direct3d11[0] == "direct3d11");
    CHECK(LauncherRendererOrder(false, "direct3d11") == linux_order);

    // The launcher never draws through Vulkan or OpenGL, by default or by request.
    for (const bool is_windows : {true, false}) {
        for (const char* request : {"auto", "software", "direct3d11", "vulkan", "opengl", ""}) {
            for (const std::string_view name : LauncherRendererOrder(is_windows, request)) {
                CHECK(name.empty() || name == "software" || name == "direct3d11");
            }
        }
    }
    CHECK(RendererModulesToPin("direct3d11").size() == 2 && RendererModulesToPin("software").empty());
}

void TestRendererSelection() {
    {
        ScriptedRenderers system;
        const RendererSelection selection = system.Select("auto", true);
        CHECK(selection.opened && selection.effective == "direct3d11" && !selection.fallback);
        CHECK(selection.attempts.size() == 1 && !selection.attempts[0].failure);
        CHECK(system.events == std::vector<std::string>{"open:direct3d11"});
        CHECK(Contains(RendererResultLine(selection), "effective=direct3d11 fallback=0"));
    }
    {
        ScriptedRenderers system;
        system.failing = {"direct3d11"};
        const RendererSelection selection = system.Select("auto", true);
        CHECK(selection.opened && selection.effective == "software" && selection.fallback);
        CHECK(selection.attempts.size() == 2 && selection.attempts[0].failure && !selection.attempts[1].failure);
        CHECK((system.events == std::vector<std::string>{"open:direct3d11", "discard", "open:software"}));
        const std::string line = RendererResultLine(selection);
        CHECK(Contains(line, "effective=software fallback=1 fallback_reason=direct3d11_create"));
        CHECK(Contains(RendererAttemptLine(selection.attempts[0]), "attempt=direct3d11 result=failed stage=create"));
        CHECK(Contains(RendererAttemptLine(selection.attempts[1]), "attempt=software result=ok"));
    }
    for (const RendererStage stage : {RendererStage::kPin, RendererStage::kProbe, RendererStage::kBackend}) {
        // A failure after the renderer exists (first frame, ImGui backend) is cleaned up before software is tried.
        ScriptedRenderers system;
        system.failing = {"direct3d11"};
        system.stage = stage;
        const RendererSelection selection = system.Select("auto", true);
        CHECK(selection.opened && selection.effective == "software" && selection.fallback);
        CHECK((system.events == std::vector<std::string>{"open:direct3d11", "discard", "open:software"}));
        CHECK(Contains(RendererResultLine(selection), std::string("direct3d11_") + RendererStageName(stage)));
    }
    {
        ScriptedRenderers system;
        system.failing = {"direct3d11", "software"};
        const RendererSelection selection = system.Select("auto", true);
        CHECK(!selection.opened && selection.effective.empty());
        CHECK(selection.attempts.size() == 2);
        CHECK((system.events == std::vector<std::string>{"open:direct3d11", "discard", "open:software", "discard"}));
        CHECK(RendererResultLine(selection) == "Launcher: startup: renderer effective=none");
        const std::string text = RendererFailureText(selection);
        CHECK(Contains(text, "direct3d11: scripted failure") && Contains(text, "software: scripted failure"));
    }
    {
        ScriptedRenderers system;
        const RendererSelection selection = system.Select("software", true);
        CHECK(selection.opened && selection.effective == "software" && !selection.fallback && selection.requested == "software");
        CHECK(system.events == std::vector<std::string>{"open:software"});
        CHECK(Contains(RendererRequestLine("software", true), "requested=software order=software"));
    }
    {
        ScriptedRenderers system;
        system.failing = {"software"};
        const RendererSelection selection = system.Select("software", true);
        CHECK(!selection.opened && selection.attempts.size() == 1);
    }
    {
        // Asking for Direct3D 11 by name is a diagnostic: it does not fall back.
        ScriptedRenderers system;
        system.failing = {"direct3d11"};
        const RendererSelection selection = system.Select("direct3d11", true);
        CHECK(!selection.opened && selection.attempts.size() == 1);
        CHECK((system.events == std::vector<std::string>{"open:direct3d11", "discard"}));
    }
    {
        // Linux: SDL's own choice first, then software.
        ScriptedRenderers system;
        const RendererSelection selection = system.Select("auto", false);
        CHECK(selection.opened && selection.effective == "accelerated" && !selection.fallback);
        CHECK(system.events == std::vector<std::string>{"open:"});
        CHECK(Contains(RendererRequestLine("auto", false), "order=accelerated,software"));
    }
    {
        ScriptedRenderers system;
        system.failing = {""};
        const RendererSelection selection = system.Select("auto", false);
        CHECK(selection.opened && selection.effective == "software" && selection.fallback);
        CHECK((system.events == std::vector<std::string>{"open:", "discard", "open:software"}));
        CHECK(Contains(RendererResultLine(selection), "fallback_reason=accelerated_create"));
    }
    {
        ScriptedRenderers system;
        system.failing = {"", "software"};
        const RendererSelection selection = system.Select("auto", false);
        CHECK(!selection.opened && system.events.size() == 4);
    }
    CHECK(Contains(StartupFailureLine(StartupFailure::kSdlVideo, "x"), "kind=sdl_video"));
    CHECK(Contains(StartupFailureLine(StartupFailure::kNoDisplay, "x"), "kind=no_display"));
    CHECK(Contains(StartupFailureLine(StartupFailure::kWindow, "x"), "kind=window"));
    CHECK(Contains(StartupFailureLine(StartupFailure::kRenderer, "x"), "kind=renderer"));
}

// ---- a renderer attempt that never returns ----

// Thrown out of a scripted attempt where a driver would end the process: nothing after it in the attempt runs.
struct ProcessEnded {};

std::string ReadText(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

struct ScriptedModules {
    std::vector<std::string> calls;
    std::vector<std::string> unloadable;
    std::vector<std::pair<std::string, std::string>> loaded_elsewhere;  // module, file already loaded before the pin

    RendererModuleCalls Calls() {
        return {[this](std::string_view module) {
                    calls.push_back("keep:" + std::string(module));
                    for (const std::string& bad : unloadable) {
                        if (bad == module) {
                            return false;
                        }
                    }
                    return true;
                },
                [this](std::string_view module) {
                    calls.push_back("origin:" + std::string(module));
                    for (const auto& [name, file] : loaded_elsewhere) {
                        if (name == module) {
                            return file;
                        }
                    }
                    return std::string();
                }};
    }
};

void TestRendererModulePins() {
    {
        ScriptedModules system;
        const RendererModulePins pins = PinRendererModules("direct3d11", system.Calls());
        CHECK(pins.pinned == 2 && pins.unpinned.empty() && pins.foreign.empty());
        CHECK((system.calls == std::vector<std::string>{"keep:d3d11.dll", "origin:d3d11.dll", "keep:dxgi.dll", "origin:dxgi.dll"}));
    }
    {
        ScriptedModules system;
        system.loaded_elsewhere = {{"dxgi.dll", "C:\\Games\\Odin Sphere Leifthrasir\\dxgi.dll"}};
        const RendererModulePins pins = PinRendererModules("direct3d11", system.Calls());
        CHECK(pins.pinned == 2 && pins.unpinned.empty() && pins.foreign.size() == 1);
        CHECK(pins.foreign[0] == "Launcher: startup: renderer module dxgi.dll is not the system copy: C:\\Games\\Odin Sphere Leifthrasir\\dxgi.dll");
    }
    {
        ScriptedModules system;
        system.unloadable = {"d3d11.dll"};
        const RendererModulePins pins = PinRendererModules("direct3d11", system.Calls());
        CHECK(pins.pinned == 0 && pins.unpinned == "d3d11.dll" && pins.foreign.empty());
        CHECK(system.calls == std::vector<std::string>{"keep:d3d11.dll"});
    }
    {
        ScriptedModules system;
        system.unloadable = {"dxgi.dll"};
        const RendererModulePins pins = PinRendererModules("direct3d11", system.Calls());
        CHECK(pins.pinned == 1 && pins.unpinned == "dxgi.dll");
    }
    for (const char* renderer : {"software", ""}) {
        ScriptedModules system;
        const RendererModulePins pins = PinRendererModules(renderer, system.Calls());
        CHECK(pins.pinned == 0 && pins.unpinned.empty() && system.calls.empty());
    }
    {
        // A system copy that cannot be loaded leaves Direct3D 11 out and the launcher opens with software.
        ScriptedModules system;
        system.unloadable = {"d3d11.dll"};
        std::vector<std::string> events;
        const RendererSelection selection = SelectLauncherRenderer(
            "auto", true,
            [&](std::string_view name) -> std::optional<RendererFailure> {
                events.push_back("open:" + std::string(name));
                const RendererModulePins pins = PinRendererModules(name, system.Calls());
                if (!pins.unpinned.empty()) {
                    return RendererFailure{RendererStage::kPin, "cannot keep " + pins.unpinned + " loaded"};
                }
                return std::nullopt;
            },
            [&] { events.push_back("discard"); });
        CHECK(selection.opened && selection.effective == "software" && selection.fallback);
        CHECK((events == std::vector<std::string>{"open:direct3d11", "discard", "open:software"}));
        CHECK(Contains(RendererResultLine(selection), "fallback_reason=direct3d11_pin"));
        CHECK(Contains(RendererAttemptLine(selection.attempts[0]), "stage=pin reason=cannot keep d3d11.dll loaded"));
    }
}

// Only a folder of these tests directly inside the temporary folder is ever removed.
void RemoveTestFolder(const fs::path& folder) {
    std::error_code ec;
    const fs::path temp = fs::weakly_canonical(fs::temp_directory_path(), ec);
    const fs::path target = fs::weakly_canonical(folder, ec);
    const std::string name = target.filename().string();
    const bool inside_temp = !ec && !temp.empty() && fs::equivalent(target.parent_path(), temp, ec) && !ec;
    if (!inside_temp || name.rfind("osl launcher renderer", 0) != 0) {
        std::printf("REFUSED to remove %s\n", folder.string().c_str());
        ++g_failures;
        return;
    }
    fs::remove_all(target, ec);
}

struct ScriptedStart {
    explicit ScriptedStart(fs::path file) : marker(std::move(file)) {}

    fs::path marker;
    bool windows = true;
    bool another_instance = false;
    std::vector<std::string> events;
    std::vector<std::string> failing;
    std::optional<std::string> dies;  // the renderer whose attempt ends the process at `dies_at`
    RendererStage dies_at = RendererStage::kCreate;
    std::vector<RendererMarker> seen;  // the file as each attempt found it at its first step

    RendererPlan plan;
    RendererSelection Start(std::string_view requested) {
        plan = PlanLauncherRenderer(requested, windows, ReadRendererMarker(marker),
                                    ReadRendererMarker(marker).state == RendererMarkerState::kStarted && another_instance);
        return SelectLauncherRenderer(
            plan, marker,
            [this](std::string_view name, const RendererStep& reached) -> std::optional<RendererFailure> {
                events.push_back("open:" + std::string(name));
                seen.push_back(ReadRendererMarker(marker));
                for (const RendererStage stage : {RendererStage::kPin, RendererStage::kWindow, RendererStage::kCreate,
                                                  RendererStage::kProbe, RendererStage::kBackend}) {
                    reached(stage);
                    if (dies && name == *dies && stage == dies_at) {
                        throw ProcessEnded{};
                    }
                }
                for (const std::string& bad : failing) {
                    if (bad == name) {
                        return RendererFailure{RendererStage::kProbe, "scripted failure of " + AttemptLabel(name)};
                    }
                }
                return std::nullopt;
            },
            [this] { events.push_back("discard"); });
    }
    bool StartDies(std::string_view requested) {
        try {
            Start(requested);
        } catch (const ProcessEnded&) {
            return true;
        }
        return false;
    }
};

void TestRendererStages() {
    CHECK(std::string(RendererStageName(RendererStage::kWindow)) == "window");
}

void TestRendererMarkerFormat() {
    const RendererMarker started{RendererMarkerState::kStarted, "direct3d11", "create"};
    CHECK(RendererMarkerText(started) == "state=started renderer=direct3d11 stage=create\n");
    const RendererMarker parsed = ParseRendererMarker(RendererMarkerText(started));
    CHECK(parsed.state == RendererMarkerState::kStarted && parsed.renderer == "direct3d11" && parsed.stage == "create");
    const RendererMarker interrupted = ParseRendererMarker("state=interrupted renderer=accelerated stage=first_frame\r\n");
    CHECK(interrupted.state == RendererMarkerState::kInterrupted && interrupted.renderer == "accelerated");
    for (const char* stale : {"", "graphics card detection started", "state=done renderer=direct3d11", "state=started",
                              "renderer=direct3d11 stage=create", "state=started renderer=direct3d11 garbage"}) {
        CHECK(ParseRendererMarker(stale).state == RendererMarkerState::kNone);
    }
    CHECK(ReadRendererMarker({}).state == RendererMarkerState::kNone);
    CHECK(std::string(kRendererMarker) != "osl.ini");
}

void TestRendererPlan() {
    const RendererMarker started{RendererMarkerState::kStarted, "direct3d11", "create"};
    const RendererMarker interrupted{RendererMarkerState::kInterrupted, "direct3d11", "create"};
    {
        // No record: Auto keeps Direct3D 11 first, as before.
        const RendererPlan plan = PlanLauncherRenderer("auto", true);
        CHECK(plan.order == LauncherRendererOrder(true) && plan.skipped.empty());
        CHECK(RendererRecoveryLine(plan).empty());
        CHECK(RendererRequestLine(plan) == "Launcher: startup: renderer requested=auto order=direct3d11,software");
        CHECK(RendererRequestLine(plan) == RendererRequestLine("auto", true));
    }
    {
        const RendererPlan plan = PlanLauncherRenderer("auto", true, started, false);
        CHECK((plan.order == std::vector<std::string_view>{"software"}) && plan.skipped == "direct3d11");
        CHECK(RendererRecoveryLine(plan) == "Launcher: startup: renderer skipped=direct3d11 reason=last_start_unfinished "
                                            "unfinished=direct3d11_create file=launcher_renderer.pending");
        CHECK(RendererRequestLine(plan) == "Launcher: startup: renderer requested=auto order=software");
        CHECK(EarlierInterruption(plan) && EarlierInterruption(plan)->state == RendererMarkerState::kInterrupted);
    }
    {
        const RendererPlan plan = PlanLauncherRenderer("auto", true, started, true);
        CHECK(plan.skipped == "direct3d11" && Contains(RendererRecoveryLine(plan), "reason=another_instance_running"));
        CHECK(!EarlierInterruption(plan));
    }
    {
        const RendererPlan plan = PlanLauncherRenderer("auto", true, interrupted, true);
        CHECK(plan.skipped == "direct3d11" && Contains(RendererRecoveryLine(plan), "reason=earlier_start_unfinished"));
        CHECK(EarlierInterruption(plan).has_value());
    }
    {
        // A renderer asked for by name is tried whatever the record says.
        const RendererPlan d3d = PlanLauncherRenderer("direct3d11", true, interrupted, false);
        CHECK((d3d.order == std::vector<std::string_view>{"direct3d11"}) && d3d.skipped.empty());
        const RendererPlan software = PlanLauncherRenderer("software", true, interrupted, false);
        CHECK((software.order == std::vector<std::string_view>{"software"}) && software.skipped.empty());
    }
    {
        // Linux: SDL's own accelerated choice is the one left out.
        const RendererMarker accelerated{RendererMarkerState::kStarted, "accelerated", "first_frame"};
        const RendererPlan plan = PlanLauncherRenderer("auto", false, accelerated, false);
        CHECK((plan.order == std::vector<std::string_view>{"software"}) && plan.skipped == "accelerated");
        CHECK(Contains(RendererRecoveryLine(plan), "unfinished=accelerated_first_frame"));
    }
    for (const bool is_windows : {true, false}) {
        for (const RendererMarker& found : {started, interrupted}) {
            for (const char* request : {"auto", "software", "direct3d11"}) {
                CHECK(!PlanLauncherRenderer(request, is_windows, found, false).order.empty());
            }
        }
    }
}

void TestInterruptedRendererRecovery() {
    // A first start: no user folder, no osl.ini, a path with spaces, Auto.
    const fs::path folder = fs::temp_directory_path() / "osl launcher renderer tests";
    RemoveTestFolder(folder);
    const fs::path user = folder / "Program Files (x86)" / "Odin Sphere Leifthrasir PC" / "user";
    const fs::path marker = user / kRendererMarker;
    CHECK(!fs::exists(user));

    {
        // Direct3D 11 works: recorded step by step while it opens, gone once it returned.
        std::vector<std::string> stages;
        const RendererSelection selection = SelectLauncherRenderer(
            PlanLauncherRenderer("auto", true, ReadRendererMarker(marker)), marker,
            [&](std::string_view name, const RendererStep& reached) -> std::optional<RendererFailure> {
                CHECK(name == "direct3d11");
                for (const RendererStage stage : {RendererStage::kPin, RendererStage::kWindow, RendererStage::kCreate,
                                                  RendererStage::kProbe, RendererStage::kBackend}) {
                    reached(stage);
                    const RendererMarker now = ReadRendererMarker(marker);
                    CHECK(now.state == RendererMarkerState::kStarted && now.renderer == "direct3d11");
                    stages.push_back(now.stage);
                }
                return std::nullopt;
            },
            [] { CHECK(false); });
        CHECK(selection.opened && selection.effective == "direct3d11" && !selection.fallback && !selection.marker_unwritable);
        CHECK((stages == std::vector<std::string>{"pin", "window", "create", "first_frame", "imgui_backend"}));
        CHECK(fs::is_directory(user) && !fs::exists(marker));
        CHECK(Contains(RendererResultLine(selection), "effective=direct3d11 fallback=0") &&
              !Contains(RendererResultLine(selection), "skipped="));
    }
    {
        // A failure Direct3D 11 returns, after part of it opened: released, then software, which writes nothing; the next
        // start tries Direct3D 11 again.
        ScriptedStart start{marker};
        start.failing = {"direct3d11"};
        const RendererSelection selection = start.Start("auto");
        CHECK(selection.opened && selection.effective == "software" && selection.fallback);
        CHECK((start.events == std::vector<std::string>{"open:direct3d11", "discard", "open:software"}));
        CHECK(start.seen.size() == 2 && start.seen[0].state == RendererMarkerState::kStarted &&
              start.seen[1].state == RendererMarkerState::kNone);
        CHECK(!fs::exists(marker) && Contains(RendererResultLine(selection), "fallback_reason=direct3d11_first_frame"));
        ScriptedStart next{marker};
        CHECK(next.Start("auto").effective == "direct3d11" && next.events.front() == "open:direct3d11");
    }
    {
        // The reported failure: the Direct3D 11 attempt never returns. Before the fix every start tried it again.
        ScriptedStart first{marker};
        first.dies = "direct3d11";
        CHECK(first.StartDies("auto"));
        CHECK((first.events == std::vector<std::string>{"open:direct3d11"}));
        const RendererMarker left = ReadRendererMarker(marker);
        CHECK(left.state == RendererMarkerState::kStarted && left.renderer == "direct3d11" && left.stage == "create");

        // The next start opens with software and keeps the record.
        ScriptedStart second{marker};
        second.dies = "direct3d11";
        const RendererSelection recovered = second.Start("auto");
        CHECK(recovered.opened && recovered.effective == "software" && !recovered.fallback && recovered.skipped == "direct3d11");
        CHECK((second.events == std::vector<std::string>{"open:software"}));
        CHECK(Contains(RendererRecoveryLine(second.plan), "reason=last_start_unfinished unfinished=direct3d11_create"));
        CHECK(Contains(RendererResultLine(recovered), "effective=software fallback=0 skipped=direct3d11"));
        const RendererMarker kept = ReadRendererMarker(marker);
        CHECK(kept.state == RendererMarkerState::kInterrupted && kept.stage == "create");

        // And every start after it, without trying Direct3D 11 again: no start fails in turn.
        for (int i = 0; i < 3; ++i) {
            ScriptedStart later{marker};
            later.dies = "direct3d11";
            const RendererSelection selection = later.Start("auto");
            CHECK(selection.effective == "software" && (later.events == std::vector<std::string>{"open:software"}));
            CHECK(Contains(RendererRecoveryLine(later.plan), "reason=earlier_start_unfinished"));
            CHECK(ReadRendererMarker(marker).state == RendererMarkerState::kInterrupted);
        }
        // Software recovery mode leaves the record alone.
        ScriptedStart software{marker};
        CHECK(software.Start("software").effective == "software" && ReadRendererMarker(marker).state == RendererMarkerState::kInterrupted);
        // Direct3D 11 asked for by name: a returned failure keeps the record, an opened one clears it.
        ScriptedStart failing{marker};
        failing.failing = {"direct3d11"};
        CHECK(!failing.Start("direct3d11").opened && ReadRendererMarker(marker).state == RendererMarkerState::kInterrupted);
        ScriptedStart dying{marker};
        dying.dies = "direct3d11";
        dying.dies_at = RendererStage::kBackend;
        CHECK(dying.StartDies("direct3d11"));
        CHECK(ReadRendererMarker(marker).state == RendererMarkerState::kStarted && ReadRendererMarker(marker).stage == "imgui_backend");
        ScriptedStart after{marker};
        CHECK(after.Start("auto").effective == "software" && ReadRendererMarker(marker).stage == "imgui_backend");
        ScriptedStart retry{marker};
        CHECK(retry.Start("direct3d11").effective == "direct3d11" && !fs::exists(marker));
        ScriptedStart restored{marker};
        CHECK(restored.Start("auto").effective == "direct3d11" && restored.plan.skipped.empty());
    }
    {
        // A record another running copy may still be writing: software for this start only, the record stays as it is.
        CHECK(WriteRendererMarker(marker, {RendererMarkerState::kStarted, "direct3d11", "window"}));
        ScriptedStart start{marker};
        start.another_instance = true;
        CHECK(start.Start("auto").effective == "software" && (start.events == std::vector<std::string>{"open:software"}));
        CHECK(ReadRendererMarker(marker).state == RendererMarkerState::kStarted);
        RemoveRendererMarker(marker);
        ScriptedStart next{marker};
        CHECK(next.Start("auto").effective == "direct3d11");
    }
    {
        // Every renderer fails after a skip: the message names the skipped one too.
        CHECK(WriteRendererMarker(marker, {RendererMarkerState::kInterrupted, "direct3d11", "create"}));
        ScriptedStart start{marker};
        start.failing = {"software"};
        const RendererSelection selection = start.Start("auto");
        CHECK(!selection.opened && RendererResultLine(selection) == "Launcher: startup: renderer effective=none");
        const std::string text = RendererFailureText(selection);
        CHECK(Contains(text, "direct3d11: skipped") && Contains(text, "software: scripted failure"));
        CHECK((start.events == std::vector<std::string>{"open:software", "discard"}));
        RemoveRendererMarker(marker);
    }
    {
        // Linux: the accelerated attempt is recorded and skipped the same way.
        ScriptedStart first{marker};
        first.windows = false;
        first.dies = "";
        first.dies_at = RendererStage::kProbe;
        CHECK(first.StartDies("auto") && ReadRendererMarker(marker).renderer == "accelerated");
        ScriptedStart second{marker};
        second.windows = false;
        CHECK(second.Start("auto").effective == "software" && second.plan.skipped == "accelerated");
        RemoveRendererMarker(marker);
    }
    {
        // No marker file (page screenshots): a file left in the folder is not read and nothing is written.
        CHECK(WriteRendererMarker(marker, {RendererMarkerState::kInterrupted, "direct3d11", "create"}));
        const std::string before = ReadText(marker);
        ScriptedStart start{fs::path()};
        CHECK(start.Start("auto").effective == "direct3d11" && start.seen.front().state == RendererMarkerState::kNone);
        CHECK(ReadText(marker) == before);
        RemoveRendererMarker(marker);
    }
    {
        // A record that cannot be written never keeps the launcher from opening.
        const fs::path blocked = folder / "not a folder";
        { std::ofstream(blocked) << "file\n"; }
        ScriptedStart start{blocked / kRendererMarker};
        const RendererSelection selection = start.Start("auto");
        CHECK(selection.opened && selection.effective == "direct3d11" && selection.marker_unwritable);
    }
    {
        // The game's settings next to the record are never touched.
        const fs::path settings = user / "osl.ini";
        { std::ofstream(settings, std::ios::binary) << "renderer=d3d11\nlauncher_renderer=x\n"; }
        ScriptedStart first{marker};
        first.dies = "direct3d11";
        CHECK(first.StartDies("auto"));
        ScriptedStart second{marker};
        CHECK(second.Start("auto").effective == "software");
        CHECK(ReadText(settings) == "renderer=d3d11\nlauncher_renderer=x\n");
    }
    RemoveTestFolder(folder);
    CHECK(!fs::exists(folder));
}

void TestLauncherRenderer() {
    const fs::path source(OSL_SOURCE_DIR);
    const std::vector<std::string_view> windows = LauncherRendererOrder(true);
    CHECK(windows.size() == 2 && windows[0] == "direct3d11" && windows[1] == "software");
    const std::vector<std::string_view> linux_order = LauncherRendererOrder(false);
    CHECK(linux_order.size() == 2 && linux_order[0].empty() && linux_order[1] == "software");
    for (const std::string_view name : windows) {
        CHECK(!name.empty());
        CHECK(name == "software" || !RendererModulesToPin(name).empty());
    }
    const std::vector<std::string_view> pins = RendererModulesToPin("direct3d11");
    CHECK(pins.size() == 2 && pins[0] == "d3d11.dll" && pins[1] == "dxgi.dll");
    CHECK(RendererModulesToPin("software").empty() && RendererModulesToPin("").empty() &&
          RendererModulesToPin("opengl").empty());

    const std::string host = ReadAll(source / "launcher" / "host.cpp");
    const std::string open = Between(host, "std::optional<RendererFailure> LauncherHost::OpenRenderer(", "bool LauncherHost::Open(");
    CHECK(!open.empty());
    const size_t pin = open.find("PinRendererModules(name, {PinModule, ForeignModulePath})");
    const size_t pin_skip = open.find("return RendererFailure{RendererStage::kPin", pin);
    const size_t window = open.find("OpenWindow(options, geometry)", pin);
    const size_t made = open.find("SDL_CreateRenderer(window_,", window);
    const size_t first_frame = open.find("ProbeFirstFrame()", made);
    const size_t vsync = open.find("ConfigureVsync();", first_frame);
    const size_t imgui_sdl = open.find("ImGui_ImplSDL3_InitForSDLRenderer(", vsync);
    const size_t imgui_renderer = open.find("ImGui_ImplSDLRenderer3_Init(", imgui_sdl);
    CHECK(pin != std::string::npos && pin_skip != std::string::npos && made != std::string::npos && imgui_renderer != std::string::npos);
    CHECK(pin < pin_skip && pin_skip < window && window < made && made < first_frame && first_frame < vsync &&
          vsync < imgui_sdl && imgui_sdl < imgui_renderer);
    const std::string opener = Between(host, "bool LauncherHost::Open(", "// On a Windows GDI window");
    CHECK(opener.find("SelectLauncherRenderer(") != std::string::npos);
    CHECK(opener.find("options.renderer, kWindows,") != std::string::npos);
    CHECK(opener.find("[this] { ReleaseWindow(); }") != std::string::npos);
    CHECK(host.find("SDL_CreateRenderer(") == host.rfind("SDL_CreateRenderer("));
    CHECK(host.find("SDL_HINT_RENDER_DRIVER") == std::string::npos);
    const std::string probe_frame = Between(host, "LauncherHost::ProbeFirstFrame() {", "std::optional<RendererFailure> LauncherHost::OpenRenderer(");
    for (const char* step : {"SDL_CreateTexture(", "SDL_UpdateTexture(", "SDL_RenderClear(", "SDL_RenderTexture(", "SDL_RenderPresent("}) {
        CHECK(probe_frame.find(step) != std::string::npos);
    }
    CHECK(probe_frame.find("SDL_DestroyTexture(texture);") != std::string::npos);
    std::string host_lower = host;
    std::transform(host_lower.begin(), host_lower.end(), host_lower.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    CHECK(host_lower.find("vulkan") == std::string::npos && host_lower.find("sdl_window_opengl") == std::string::npos);
    const std::string pin_module = Between(host, "bool PinModule(std::string_view name) {", "int64_t ThreadCpuNs()");
    CHECK(pin_module.find("LoadLibraryExW(") != std::string::npos &&
          pin_module.find("LOAD_LIBRARY_SEARCH_SYSTEM32") != std::string::npos);
    CHECK(host.find("LoadLibraryW(") == std::string::npos && host.find("SetDefaultDllDirectories") == std::string::npos);
    CHECK(pin_module.find("GET_MODULE_HANDLE_EX_FLAG_PIN") != std::string::npos);
    CHECK(host.find("FreeLibrary") == std::string::npos);
    CHECK(host.find("RendererSelectedLine(renderer_name_, selection.fallback, pinned_modules_)") != std::string::npos);
    CHECK(host.find("Launcher: window %dx%d at %.2fx display scale, %s renderer") != std::string::npos);
    CHECK(RendererSelectedLine("direct3d11", false, 2) ==
          "Launcher telemetry: renderer_selected renderer=direct3d11 fallback=0 pinned_modules=2");
    CHECK(RendererSelectedLine("software", true, 2) ==
          "Launcher telemetry: renderer_selected renderer=software fallback=1 pinned_modules=2");

    // Teardown stays textures, ImGui, renderer, window, SDL, and the game starts only after the host closed. A failed
    // attempt runs the same release before the next renderer is tried.
    const std::string release = Between(host, "void LauncherHost::ReleaseWindow() {", "void LauncherHost::Close() {");
    const size_t textures = release.find("SDL_DestroyTexture(texture);");
    const size_t renderer_backend = release.find("ImGui_ImplSDLRenderer3_Shutdown();");
    const size_t sdl_backend = release.find("ImGui_ImplSDL3_Shutdown();");
    const size_t imgui = release.find("ImGui::DestroyContext(imgui_);");
    const size_t renderer = release.find("SDL_DestroyRenderer(renderer_);");
    const size_t window_destroyed = release.find("SDL_DestroyWindow(window_);");
    CHECK(textures != std::string::npos && textures < renderer_backend && renderer_backend < sdl_backend &&
          sdl_backend < imgui && imgui < renderer && renderer < window_destroyed);
    CHECK(release.find("if (renderer_backend_) {") != std::string::npos && release.find("if (sdl_backend_) {") != std::string::npos);
    const std::string close = Between(host, "void LauncherHost::Close() {", "bool LauncherHost::PumpEvents()");
    CHECK(close.find("ReleaseWindow();") != std::string::npos && close.find("ReleaseWindow();") < close.find("SDL_Quit();"));
    const std::string app = ReadAll(source / "launcher" / "launcher.cpp");
    const std::string run = Between(app, "bool Run(Outcome& outcome) {", "Outcome Frame() {");
    const size_t loop_end = run.find("while (outcome == Outcome::kRunning) {");
    const size_t closed = run.find("host_.Close();");
    CHECK(loop_end != std::string::npos && closed != std::string::npos && loop_end < closed);
    CHECK(run.find("return true;", closed) != std::string::npos);
    const std::string entry = Between(app, "extern \"C\" OslLauncherResult osl_launcher_run(", "\n}\n");
    const size_t ran = entry.find("app.Run(outcome)");
    CHECK(ran != std::string::npos && ran < entry.find("OSL_LAUNCHER_PLAY : OSL_LAUNCHER_QUIT"));
    const std::string explain = Between(app, "OslLauncherResult PlayOrExplain(", "} // namespace");
    CHECK(explain.find("LauncherHost host;") != std::string::npos && explain.find("host.Open(options)") != std::string::npos);
    CHECK(explain.find("SDL_CreateRenderer") == std::string::npos && explain.find("host.WaitForFrame()") != std::string::npos);

    // The launcher's choice never reaches the GPU shim.
    const std::string shim = ReadAll(source / "gpu" / "shim" / "window.cpp");
    CHECK(shim.find("SDL_SOFTWARE_RENDERER") == std::string::npos && shim.find("direct3d11") == std::string::npos);
}

// What the launcher does when it cannot open, the command line option, the log lines and the recovery record.
void TestLauncherStartup() {
    const fs::path source(OSL_SOURCE_DIR);
    const std::string app = ReadAll(source / "launcher" / "launcher.cpp");
    const std::string host = ReadAll(source / "launcher" / "host.cpp");
    const std::string loader = ReadAll(source / "src" / "loader.c");
    const std::string header = ReadAll(source / "launcher" / "osl_launcher.h");

    // A launcher that cannot open says so and starts nothing; skipping the launcher on purpose still plays.
    const std::string entry = Between(app, "extern \"C\" OslLauncherResult osl_launcher_run(", "\n}\n");
    const std::string failed = Between(entry, "if (!app.Run(outcome)) {", "}");
    CHECK(failed.find("ReportLauncherFailure(app.failure_text(), SoftwareRecovery(*config))") != std::string::npos);
    CHECK(failed.find("PlayOrExplain") == std::string::npos && failed.find("PlayOrExplain") == std::string::npos &&
          failed.find("OSL_LAUNCHER_PLAY") == std::string::npos);
    const std::string report = Between(app, "OslLauncherResult ReportLauncherFailure(", "OslLauncherResult PlayOrExplain(");
    CHECK(report.find("ShowNativeError(") != std::string::npos && report.find("return OSL_LAUNCHER_BLOCKED;") != std::string::npos);
    CHECK(report.find("OSL_LAUNCHER_PLAY") == std::string::npos && report.find("--launcher --launcher-renderer software") != std::string::npos);
    CHECK(loader.find("if (launched==OSL_LAUNCHER_BLOCKED) exit(1);") != std::string::npos);
    CHECK(host.find("MessageBoxW(nullptr") != std::string::npos);
    const std::string explain = Between(app, "OslLauncherResult PlayOrExplain(", "} // namespace");
    CHECK(explain.find("ShowNativeError(") != std::string::npos && explain.find("options.renderer =") != std::string::npos);

    // --launcher-renderer: parsed and checked before anything starts, never saved, never given to the game.
    const size_t parsed = loader.find("\"--launcher-renderer\"");
    CHECK(parsed != std::string::npos && parsed < loader.find("osl_resolve_paths(&request,&paths)) fail("));
    CHECK(loader.find("osl_launcher_renderer_known(argv[i+1])") != std::string::npos);
    CHECK(loader.find("log_path[0] ? log_path : NULL,launcher_renderer}") != std::string::npos);
    CHECK(loader.find("[--launcher-renderer %s]") != std::string::npos);
    CHECK(header.find("const char *launcher_renderer;") != std::string::npos && header.find("int osl_launcher_renderer_known(") != std::string::npos);
    const std::string requested = Between(app, "std::string RequestedRenderer(", "bool SoftwareRecovery(");
    CHECK(requested.find("launcher_renderer") != std::string::npos);
    CHECK(requested.find("settings") == std::string::npos && requested.find("Set(") == std::string::npos);
    // Startup diagnostics: every step is a line of its own, flushed before the next driver call.
    for (const char* part : {"RendererRequestLine(plan)", "RendererAttemptLine(", "RendererResultLine(selection)",
                             "StartupFailureLine(failure, detail)", "Launcher: startup: renderer trying=",
                             "failure_text_.clear();", "std::fflush(nullptr);"}) {
        CHECK(host.find(part) != std::string::npos);
    }
    CHECK(host.find("OpenRenderer(options, geometry, name, reached)") != std::string::npos);
    CHECK(host.find("renderer trying=") < host.find("OpenRenderer(options, geometry, name, reached)"));
    // Issue #109: an attempt that never returns is on record before each step's driver call, and the next start reads it
    // before the order is logged and tried.
    const std::string open_host = Between(host, "bool LauncherHost::Open(", "// On a Windows GDI window");
    const size_t read_marker = open_host.find("ReadRendererMarker(options.renderer_marker)");
    const size_t planned = open_host.find("PlanLauncherRenderer(options.renderer, kWindows, found, another)");
    const size_t recovery_logged = open_host.find("RendererRecoveryLine(plan)");
    const size_t order_logged = open_host.find("LogLine(RendererRequestLine(plan));");
    const size_t selected = open_host.find("SelectLauncherRenderer(\n        plan, options.renderer_marker,");
    CHECK(read_marker != std::string::npos && planned != std::string::npos && recovery_logged != std::string::npos &&
          order_logged != std::string::npos && selected != std::string::npos);
    CHECK(read_marker < planned && planned < recovery_logged && recovery_logged < order_logged && order_logged < selected);
    CHECK(open_host.find("options.another_instance()") != std::string::npos &&
          open_host.find("found.state == RendererMarkerState::kStarted && options.another_instance") != std::string::npos);
    CHECK(open_host.find("selection.marker_unwritable") != std::string::npos);
    const std::string attempt = Between(host, "std::optional<RendererFailure> LauncherHost::OpenRenderer(", "bool LauncherHost::Open(");
    const std::vector<std::pair<const char*, const char*>> steps = {
        {"reached(RendererStage::kPin);", "PinRendererModules(name, {PinModule, ForeignModulePath})"},
        {"reached(RendererStage::kWindow);", "window_ = OpenWindow(options, geometry);"},
        {"reached(RendererStage::kCreate);", "SDL_CreateRenderer(window_,"},
        {"reached(RendererStage::kProbe);", "ProbeFirstFrame()"},
        {"reached(RendererStage::kBackend);", "ImGui::CreateContext()"}};
    size_t previous = 0;
    for (const auto& [step, call] : steps) {
        const size_t at = attempt.find(step), made = attempt.find(call);
        CHECK(at != std::string::npos && made != std::string::npos && previous <= at && at < made);
        previous = made;
    }
    CHECK(attempt.find("return RendererFailure{RendererStage::kWindow, SdlError(\"window\")};") != std::string::npos);
    // The launcher renderer's record never reaches the game's settings or its renderer.
    CHECK(host.find("kRendererKey") == std::string::npos && host.find("osl.ini") == std::string::npos &&
          host.find("settings") == std::string::npos);
    const std::string record = Between(app, "void RecordRendererAttempts(", "std::vector<std::string> ListGpuNames()");
    CHECK(record.find("/ kRendererMarker;") != std::string::npos && record.find("OtherProcessRunning(") != std::string::npos);
    CHECK(record.find("Set(") == std::string::npos && record.find("settings") == std::string::npos);
    const std::string run_open = Between(app, "bool Run(Outcome& outcome) {", "host_.Open(options)");
    CHECK(run_open.find("if (!options.hidden) {\n            RecordRendererAttempts(options, config_);") != std::string::npos);
    CHECK(Between(app, "OslLauncherResult PlayOrExplain(", "} // namespace")
              .find("RecordRendererAttempts(options, config);") != std::string::npos);

    // Software recovery mode does not ask Vulkan for the graphics cards.
    CHECK(app.find("if (!SoftwareRecovery(config_)) {\n            gpu_names_ = ListGpuNames();") != std::string::npos);

    // The guest's address range is taken before the launcher loads a graphics driver.
    const size_t reserved = loader.find("    runtime_memory_reserve();");
    const size_t launched = loader.find("osl_launcher_run(&launcher)");
    CHECK(reserved != std::string::npos && launched != std::string::npos && reserved < launched);
}

// ---- frame pacing and telemetry ----

struct LoopRun {
    int frames = 0;
    int64_t slept_ns = 0;
};

// The launcher's visible loop on a virtual clock: the frame cap's waits, a render of render_ns and a present that
// blocks until the next VSync of sdl_vsync_ns.
LoopRun SimulateVisibleLoop(int64_t interval_ns, int64_t render_ns, int64_t sdl_vsync_ns, int64_t oversleep_ns,
                            int64_t duration_ns) {
    FramePacer pacer(interval_ns);
    LoopRun run;
    int64_t now = 0, last_present = 0;
    while (now < duration_ns) {
        const FrameWait next = pacer.Next(now);
        if (!next.draw) {
            now += next.wait_ns + oversleep_ns;
            run.slept_ns += next.wait_ns + oversleep_ns;
            continue;
        }
        now += render_ns;
        if (sdl_vsync_ns > 0 && now < last_present + sdl_vsync_ns) {
            run.slept_ns += last_present + sdl_vsync_ns - now;
            now = last_present + sdl_vsync_ns;
        }
        last_present = now;
        ++run.frames;
    }
    return run;
}

bool TelemetryTokensOnly(const std::string& line) {
    const std::string prefix = "Launcher telemetry: ";
    if (line.rfind(prefix, 0) != 0) {
        return false;
    }
    for (size_t i = prefix.size(); i < line.size(); ++i) {
        const char c = line[i];
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '=' || c == '.' || c == ' ')) {
            return false;
        }
    }
    return true;
}

struct MonitorRun {
    int samples = 0, first = 0, rate = 0, stall = 0;
    std::optional<LoopSample> last;
};

// Frames every period_ns with the given times; the UI thread's CPU clock runs at a quarter of the wall clock.
MonitorRun FeedMonitor(int64_t period_ns, const FrameTimes& times, int64_t seconds, int64_t wait_ns = 0) {
    LoopMonitor monitor;
    MonitorRun run;
    for (int64_t t = 0; t <= seconds * kNsPerSecond; t += period_ns) {
        monitor.Waited(wait_ns);
        if (std::optional<LoopSample> sample = monitor.FrameDrawn(t, times, t / 4)) {
            ++run.samples;
            run.first += sample->first ? 1 : 0;
            run.rate += sample->excessive_rate ? 1 : 0;
            run.stall += sample->present_stall ? 1 : 0;
            run.last = sample;
        }
    }
    return run;
}

void TestLauncherPresentation() {
    const int64_t interval = kLauncherFrameNs;
    const fs::path source(OSL_SOURCE_DIR);

    // The 60 Hz cap does not follow the monitor: a 240 Hz VSync does not rebuild the UI 240 times a second.
    CHECK(kLauncherTargetHz == 60 && interval == 16'666'666 && FramePacer().interval_ns() == interval);
    for (const int64_t vsync : {int64_t(16'666'666), int64_t(6'944'444), int64_t(4'166'666), int64_t(0)}) {
        const LoopRun run = SimulateVisibleLoop(interval, 2 * kNsPerMs, vsync, 300'000, 10 * kNsPerSecond);
        CHECK(run.frames >= 590 && run.frames <= 601);
    }
    const LoopRun uncapped = SimulateVisibleLoop(0, 2 * kNsPerMs, 4'166'666, 0, 10 * kNsPerSecond);
    CHECK(uncapped.frames >= 2390);

    // A wait is never longer than one frame and never zero, and a stall is one frame, not a burst.
    FramePacer sweep;
    sweep.Next(0);
    int64_t worst = 0;
    bool spun = false;
    for (int64_t t = 0; t < 4 * interval; t += 37'000) {
        const FrameWait next = sweep.Next(t);
        spun = spun || (!next.draw && next.wait_ns <= 0);
        worst = next.draw ? worst : std::max(worst, next.wait_ns);
    }
    CHECK(!spun && worst <= interval);
    FramePacer stall;
    stall.Next(0);
    CHECK(stall.Next(10 * kNsPerSecond).draw && !stall.Next(10 * kNsPerSecond + 1).draw);
    FramePacer late;
    late.Next(0);
    CHECK(late.Next(interval + 5 * kNsPerMs).draw && late.Next(2 * interval).draw);
    FramePacer backwards;
    backwards.Next(10 * kNsPerSecond);
    CHECK(backwards.Next(0).wait_ns <= interval);
    FramePacer hidden(0);
    bool always = true;
    for (int i = 0; i < 1000; ++i) {
        always = always && hidden.Next(i).draw;
    }
    CHECK(always);
    CHECK(kMinimizedSleepMs >= 30);

    // The field run's pathological software present: 4 frames a second, about 245 ms each inside SDL_RenderPresent.
    const FrameTimes field{4 * kNsPerMs, 2 * kNsPerMs, 245 * kNsPerMs};
    const MonitorRun slow = FeedMonitor(251 * kNsPerMs, field, 30);
    CHECK(slow.samples >= 4 && slow.first == 1 && slow.stall == 1 && slow.rate == 0);
    CHECK(slow.last && slow.last->max_present_ns == 245 * kNsPerMs && slow.last->slow_presents == slow.last->frames);

    // A normal accelerated frame at 60 Hz: no anomaly, and the UI thread's CPU share is measured, not inferred.
    const FrameTimes normal{2 * kNsPerMs, kNsPerMs / 2, kNsPerMs};
    const MonitorRun steady = FeedMonitor(interval, normal, 30, interval - 3'500'000);
    CHECK(steady.samples >= 4 && steady.first == 1 && steady.stall == 0 && steady.rate == 0);
    CHECK(steady.last && steady.last->hz > 59.0 && steady.last->hz < 61.0);
    CHECK(steady.last && steady.last->cpu_pct >= 24 && steady.last->cpu_pct <= 25);

    // A VSync-blocked present at 30 Hz is not a stall, nor are occasional slow presents.
    const MonitorRun vsync30 = FeedMonitor(33'333'333, {2 * kNsPerMs, kNsPerMs, 30 * kNsPerMs}, 30);
    CHECK(vsync30.samples >= 4 && vsync30.stall == 0);
    LoopMonitor mixed;
    int mixed_stalls = 0, mixed_samples = 0;
    int frame = 0;
    for (int64_t t = 0; t <= 30 * kNsPerSecond; t += interval, ++frame) {
        const FrameTimes times{kNsPerMs, kNsPerMs, frame % 10 == 0 ? 120 * kNsPerMs : kNsPerMs};
        if (std::optional<LoopSample> sample = mixed.FrameDrawn(t, times)) {
            ++mixed_samples;
            mixed_stalls += sample->present_stall ? 1 : 0;
            CHECK(sample->cpu_pct == -1);
        }
    }
    CHECK(mixed_samples >= 4 && mixed_stalls == 0);
    // An uncapped loop still reports the excessive rate, once.
    const MonitorRun fast = FeedMonitor(4'166'666, normal, 30);
    CHECK(fast.rate == 1 && fast.stall == 0);
    // Nothing before the warm-up, and minimizing starts it again.
    LoopMonitor warmup;
    bool early = false;
    for (int64_t t = 0; t < LoopMonitor::kWarmupNs; t += 4'000'000) {
        early = early || warmup.FrameDrawn(t, normal).has_value();
    }
    CHECK(!early);
    warmup.Reset();
    CHECK(!warmup.FrameDrawn(100 * kNsPerSecond, normal).has_value());

    // The lines: wall-clock averages and shares; CPU appears only as the UI thread's measured time.
    LoopSample sample;
    sample.frames = 20;
    sample.elapsed_ns = 5 * kNsPerSecond;
    sample.hz = 4.0;
    sample.total = {80 * kNsPerMs, 40 * kNsPerMs, 4900 * kNsPerMs};
    sample.max_present_ns = 300 * kNsPerMs;
    sample.slow_presents = 20;
    const std::string sample_line = LoopSampleLine("software", sample);
    CHECK(sample_line ==
          "Launcher telemetry: loop_sample renderer=software frames=20 elapsed_ms=5000 effective_hz=4.0 avg_build_ms=4.0 "
          "avg_submit_ms=2.0 avg_present_ms=245.0 avg_wait_ms=0.0 present_pct=98 wait_pct=0");
    CHECK(sample_line.find("busy") == std::string::npos && sample_line.find("cpu") == std::string::npos);
    sample.cpu_pct = 12;
    CHECK(LoopSampleLine("direct3d11", sample).find(" ui_thread_cpu_pct=12") != std::string::npos);
    const std::string stall_line = PresentStallLine("software", sample);
    CHECK(stall_line.rfind("Launcher telemetry: event=launcher_present_stall renderer=software frames=20", 0) == 0);
    CHECK(stall_line.find("max_present_ms=300.0 slow_presents=20 threshold_ms=50") != std::string::npos);
    CHECK(ExcessiveRateLine("software", sample).find("event=launcher_frame_pacing_excessive target_hz=60") != std::string::npos);
    CHECK(PacingModeLine("direct3d11", {true, true}) ==
          "Launcher telemetry: frame_pacing renderer=direct3d11 requested_vsync=1 effective_vsync=1 pacing=vsync target_hz=60");
    CHECK(PacingModeLine("software", {true, false}) ==
          "Launcher telemetry: frame_pacing renderer=software requested_vsync=1 effective_vsync=0 pacing=fallback target_hz=60");
    const std::string hostile = "Direct3D C:\\Users\\someone\\game /home/x";
    CHECK(RendererLabel(hostile).find_first_of("\\/: ") == std::string::npos && RendererLabel("") == "unknown");
    for (const std::string& line : {sample_line, stall_line, ExcessiveRateLine(hostile, sample),
                                    PacingModeLine(hostile, {true, false}), RendererSelectedLine(hostile, true, 0),
                                    LoopSampleLine(hostile, sample)}) {
        CHECK(TelemetryTokensOnly(line));
    }

    // The real loops: events before every frame, waits only between frames, one timed present per frame.
    const std::string host = ReadAll(source / "launcher" / "host.cpp");
    const std::string wait = Between(host, "bool LauncherHost::WaitForFrame() {", "void LauncherHost::NoteFrameDrawn(");
    const size_t pump = wait.find("PumpEvents()");
    const size_t ready = wait.find("return true;");
    CHECK(pump != std::string::npos && ready != std::string::npos && pump < ready && ready < wait.find("SDL_DelayNS("));
    CHECK(wait.find("SDL_Delay(kMinimizedSleepMs)") != std::string::npos && wait.find("monitor_.Waited(") != std::string::npos);
    CHECK(wait.find("SDL_RenderPresent") == std::string::npos);
    CHECK(host.find("SDL_RenderPresent(renderer_);") == host.rfind("SDL_RenderPresent(renderer_);")); // the probe's is a condition
    const std::string end_frame = Between(host, "void LauncherHost::EndFrame(", "bool LauncherHost::Fullscreen()");
    const size_t presenting = end_frame.find("const int64_t presenting = NowNs();");
    const size_t present = end_frame.find("SDL_RenderPresent(renderer_);");
    const size_t presented = end_frame.find("const int64_t presented = NowNs();");
    CHECK(presenting != std::string::npos && presenting < present && present < presented && presented != std::string::npos);
    CHECK(end_frame.find("presented - presenting") != std::string::npos);
    CHECK(host.find("pacer_ = FramePacer(hidden_ ? 0 : kLauncherFrameNs);") != std::string::npos);
    CHECK(host.find("if (pacer_.interval_ns() > 0) {") != std::string::npos);
    const std::string vsync = Between(host, "void LauncherHost::ConfigureVsync() {", "void LauncherHost::Show() {");
    CHECK(vsync.find("SDL_SetRenderVSync(renderer_, 1)") != std::string::npos &&
          vsync.find("SDL_SetRenderVSync(renderer_, 0)") != std::string::npos);
    CHECK(vsync.find("SDL_GetWindowSurfaceVSync(") != std::string::npos);
    const std::string app = ReadAll(source / "launcher" / "launcher.cpp");
    const std::string loop = Between(app, "while (outcome == Outcome::kRunning) {", "host_.Close();");
    const size_t waited = loop.find("host_.WaitForFrame()");
    CHECK(waited != std::string::npos && waited < loop.find("host_.BeginFrame();"));
    CHECK(app.find("PumpEvents") == std::string::npos && app.find("SDL_Delay(") == std::string::npos);
    CHECK(app.find("options.hidden = shots != nullptr;") != std::string::npos);
    for (const char* header : {"frame_pacer.h", "launcher_renderer.h"}) {
        const std::string text = ReadAll(source / "launcher" / header);
        CHECK(!text.empty());
        for (const char* token : {"windows.h", "_WIN32", "SDL_", "<thread>"}) {
            CHECK(text.find(token) == std::string::npos);
        }
    }
}

void TestExistingSettings() {
    const fs::path file = fs::temp_directory_path() / "osl launcher renderer settings.ini";
    const std::string stored = "# mine\nrenderer=d3d11\nvsync=0\nframe_rate=120\nlauncher_width=1600\n";
    std::ofstream(file, std::ios::binary) << stored;
    LauncherSettings settings(file);
    // Where Direct3D 11 does not exist the value reads as unset, and stays in the file.
    const char* renderer = OslRenderer::Direct3D11Available ? "d3d11" : "";
    CHECK(settings.Get(kRendererKey) == renderer && settings.Get(kVSyncKey) == "0" && settings.Get(kFrameRateKey) == "120");
    CHECK(settings.Save() && ReadAll(file) == stored);
    for (const ManagedSetting& setting : ManagedSettings()) {
        CHECK(setting.key.find("launcher_renderer") == std::string_view::npos);
    }
    std::error_code ec;
    fs::remove(file, ec);
}

} // namespace

int main() {
    TestRendererValues();
    TestRendererOrder();
    TestRendererSelection();
    TestRendererModulePins();
    TestRendererStages();
    TestRendererMarkerFormat();
    TestRendererPlan();
    TestInterruptedRendererRecovery();
    TestLauncherRenderer();
    TestLauncherStartup();
    TestLauncherPresentation();
    TestExistingSettings();
    std::printf("launcher renderer and frame pacing: %d checks, %d failures\n", g_checks, g_failures);
    return g_failures ? 1 : 0;
}
