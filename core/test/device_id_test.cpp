// Per-install device id (device_id.h). Before 0.11.1 every desktop was "perun-desktop", and
// catch-up ignores frames from its own id, so two desktops never caught each other up.
// Build & run (from the repo root):
//   g++ -std=c++17 -Icore/src -I<nlohmann>/include core/test/device_id_test.cpp -lcrypto -o /tmp/dit && /tmp/dit
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <sys/stat.h>
#include "device_id.h"
#include "logos_sync/catchup.hpp"

static int fails = 0, checks = 0;
static void ok(bool c, const char *what) { checks++; if (!c) { fails++; std::printf("  FAIL %s\n", what); } }
static std::string slurp(const std::string &p) { std::ifstream f(p); return std::string((std::istreambuf_iterator<char>(f)), {}); }
static void put(const std::string &p, const std::string &s) { std::ofstream f(p, std::ios::trunc); f << s; }
static std::string mkdir() { char t[] = "/tmp/perun-dit-XXXXXX"; return std::string(::mkdtemp(t)); }

int main() {
  // Fresh install: a random id of the documented shape, persisted 0600, no previous ids.
  {
    const std::string d = mkdir();
    auto a = perun::loadOrCreateDeviceId(d, false);
    ok(a.created && a.persisted, "fresh: created + persisted");
    ok(a.id.rfind("desktop-", 0) == 0 && a.id.size() == 8 + 16, "fresh: desktop-<16 hex>");
    ok(a.id != perun::kLegacyDesktopId && a.previous.empty(), "fresh: no previous ids");
    struct stat st{};
    ok(::stat((d + "/device.json").c_str(), &st) == 0 && (st.st_mode & 0777) == 0600, "fresh: file mode 0600");
    auto b = perun::loadOrCreateDeviceId(d, true); // a restart reuses it, even with data now present
    ok(!b.created && b.id == a.id && b.previous.empty(), "restart: same id, no previous added");
    auto c = perun::loadOrCreateDeviceId(mkdir(), false);
    ok(c.id != a.id, "two installs get different ids");
  }
  // Upgrade (data exists, no saved id): new unique id, "perun-desktop" kept as previous.
  {
    const std::string d = mkdir();
    auto a = perun::loadOrCreateDeviceId(d, true);
    ok(a.created && a.id != perun::kLegacyDesktopId, "upgrade: fresh id");
    ok(a.previous.size() == 1 && a.previous[0] == perun::kLegacyDesktopId, "upgrade: previous = perun-desktop");
    auto b = perun::loadOrCreateDeviceId(d, true);
    ok(b.id == a.id && b.previous == a.previous, "upgrade: previous persisted");
    ok(perun::isOwnAuthor(b, "perun-desktop") && perun::isOwnAuthor(b, b.id), "upgrade: old + new id are own");
    ok(!perun::isOwnAuthor(b, "perun-abc") && !perun::isOwnAuthor(b, ""), "other authors are not own");
  }
  // Corrupt / wrong-typed / hostile files: regenerate, never throw.
  for (const char *bad : {"", "not json", "{\"id\":5}", "[\"desktop-1\"]", "{\"id\":\"\"}",
                          "{\"id\":\"a b\"}", "{\"id\":\"x\\u0000y\"}", "{\"id\":null,\"previous\":3}"}) {
    const std::string d = mkdir();
    put(d + "/device.json", bad);
    bool threw = false;
    perun::DeviceId a;
    try { a = perun::loadOrCreateDeviceId(d, true); } catch (...) { threw = true; }
    ok(!threw && a.created && perun::validDeviceId(a.id), bad[0] ? bad : "(empty file)");
    ok(slurp(d + "/device.json").find(a.id) != std::string::npos, "corrupt file rewritten");
  }
  {
    const std::string d = mkdir(); // bad previous entries are skipped, the id survives
    put(d + "/device.json", R"({"v":1,"id":"desktop-0011223344556677","previous":[1,"perun-desktop",{},"bad id"]})");
    auto a = perun::loadOrCreateDeviceId(d, false);
    ok(!a.created && a.id == "desktop-0011223344556677" && a.previous.size() == 1, "typed previous parse");
  }
  {
    // Unwritable dir: an id for this session, not persisted, no crash.
    auto a = perun::loadOrCreateDeviceId("/nonexistent/perun-dit", false);
    ok(a.created && !a.persisted && perun::validDeviceId(a.id), "unwritable dir: session id");
  }
  // The bug itself: catch-up ignores frames from its own id. Two desktops with the legacy id
  // never answer each other; with per-install ids B learns what A has.
  {
    std::vector<logos_sync::Event> evA(3), evB;
    for (int i = 0; i < 3; i++) evA[i].id = "ann" + std::to_string(i);
    auto stuck = logos_sync::catchup::respond(evA, logos_sync::catchup::buildInitial(evB, "perun-desktop"), "perun-desktop");
    ok(stuck.replies.empty() && stuck.serve.empty(), "same id: peer frame ignored (the bug)");
    auto a = perun::loadOrCreateDeviceId(mkdir(), true), b = perun::loadOrCreateDeviceId(mkdir(), true);
    auto st = logos_sync::catchup::respond(evA, logos_sync::catchup::buildInitial(evB, b.id), a.id);
    ok(!st.replies.empty() || !st.serve.empty(), "per-install ids: A answers B");
    // Upgraded desktops share previous="perun-desktop", but catch-up uses only the current id,
    // so an old 0.11.0 desktop's frame (from "perun-desktop") is still answered.
    auto old = logos_sync::catchup::respond(evA, logos_sync::catchup::buildInitial(evB, "perun-desktop"), a.id);
    ok(!old.replies.empty() || !old.serve.empty(), "upgraded node answers a perun-desktop peer");
  }
  std::printf("%s - %d/%d checks passed\n", fails ? "DEVICE ID FAILED" : "DEVICE ID OK", checks - fails, checks);
  return fails ? 1 : 0;
}
