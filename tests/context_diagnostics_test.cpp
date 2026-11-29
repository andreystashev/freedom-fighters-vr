#include "../src/ffvr_context.hpp"
#include "../src/ffvr_diagnostics.hpp"
#include <cstdio>
#include <cstdlib>
static unsigned checks = 0;
static void Check(bool value, const char *message) {
    ++checks;
    if (!value) {
        std::fprintf(stderr, "FAIL: %s\n", message);
        std::exit(1);
    }
}
int main() {
    ffvr::ContextPolicy policy;
    Check(!policy.Update(false, 10), "startup menu without native player camera");
    Check(!policy.Update(true, 20), "camera needs a stable witness");
    Check(!policy.Update(true, 219), "no early automatic transition");
    Check(policy.Update(true, 220), "automatic VR requires no controller chord");
    Check(!policy.Update(false, 230), "camera loss returns to menu");
    Check(!policy.Update(true, 240), "camera reappearance rearms stability timer");
    Check(policy.Update(true, 440), "automatic return after loading");
    policy.Toggle(true);
    Check(!policy.Update(true, 1000), "manual menu override is sticky");
    policy.Toggle(false);
    Check(policy.Update(false, 1100), "manual gameplay override remains available");
    policy.mode = ffvr::ContextMode::Auto;
    policy.Pause();
    Check(!policy.Update(true, 1200), "pause cannot immediately reenter gameplay");
    Check(!policy.Update(false, 1300), "pause waits for actual camera loss");
    Check(!policy.Update(true, 1400) && policy.Update(true, 1600), "resume after camera returns");
    policy.mode = ffvr::ContextMode::Auto;
    policy.Update(false, 0xfffffff0u);
    policy.Update(true, 0xfffffff8u);
    Check(policy.Update(true, 0x100u), "automatic timer survives tick wrap");
    using namespace ffvr::diagnostics;
    Mapping writer, reader;
    const DWORD pid = GetCurrentProcessId(), now = GetTickCount();
    Check(writer.Open(pid, true) && reader.Open(pid), "open same diagnostics ABI as game and host");
    State source{};
    source.tick = now;
    source.flags = Supported | Installed | CameraCandidate;
    source.candidateTick = now;
    source.observed = 0x100000001ull;
    source.applied = 7;
    writer.Write(source);
    State copy{};
    Check(reader.Read(copy, now) && copy.observed == source.observed && copy.applied == 7,
          "coherent 64-bit counters survive the shared mapping");
    Check(CameraReady(copy, now), "candidate exists before camera is applied");
    Check(!CameraReady(copy, now + 251), "stale camera does not enable VR");
    Check(!reader.Read(copy, now + 2001), "stale diagnostics rejected");
    source.tick = GetTickCount();
    source.candidateTick = source.tick;
    writer.Write(source);
    Check(reader.ReadCurrent(copy) && CameraReady(copy, GetTickCount()),
          "live freshness clock follows the stable snapshot");
    source.tick = GetTickCount() - 2001;
    writer.Write(source);
    Check(!reader.ReadCurrent(copy), "live snapshot keeps the strict stale limit");
    source.tick = GetTickCount();
    source.candidateTick = source.tick;
    writer.Write(source);
    Check(reader.ReadCurrent(copy), "cache a coherent live witness");
    wchar_t name[128]{};
    Name(name, 128, pid);
    HANDLE map = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
    auto *view = static_cast<Shared *>(MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(Shared)));
    Check(view != nullptr, "open owned fixture seqlock");
    InterlockedIncrement(&view->sequence);
    Check(!reader.Read(copy, GetTickCount()) && reader.ReadCurrent(copy) && CameraReady(copy, GetTickCount()),
          "in-flight writer preserves a still-fresh coherent witness");
    InterlockedIncrement(&view->sequence);
    UnmapViewOfFile(view);
    CloseHandle(map);
    source.tick = now;
    source.flags = Installed;
    writer.Write(source);
    Check(reader.Read(copy, now) && !CameraReady(copy, now),
          "unsupported executable cannot automatically enable VR");
    std::printf("Context and native diagnostics: %u checks passed (%u-bit)\n", checks,
                unsigned(sizeof(void *) * 8));
}
