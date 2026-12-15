// device_id.h - this install's device id (SDS senderId, HLC tie-break, catch-up `from`,
// annotation `author`). Before 0.11.1 every desktop without PERUN_DEVICE_ID used the
// constant "perun-desktop", so two desktops in one household had the SAME id and the
// catch-up self-echo filter made them ignore each other. Now: generated once per install
// ("desktop-" + 16 hex from a CSPRNG) and kept in <dataDir>/device.json (0600, atomic).
//
// device.json: {"v":1,"id":"desktop-…","previous":["perun-desktop"]}
//   previous = ids THIS install authored under before (an install that already had data
//   when the id was first generated authored as "perun-desktop"). Used ONLY for ownership
//   of local data (isOwnAuthor) - never as "self" in catch-up, because every other
//   pre-0.11.1 desktop used that same string.
//
// Plain std C++ + OpenSSL + POSIX so the unit test needs no Qt. Never throws.
#pragma once
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <fstream>
#include <random>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <nlohmann/json.hpp>
#include <openssl/rand.h>

namespace perun {

inline const char *kLegacyDesktopId = "perun-desktop";

struct DeviceId {
  std::string id;
  std::vector<std::string> previous; // this install's earlier ids (ownership only)
  bool created = false;              // generated during this call
  bool persisted = true;             // false: could not write device.json (id is per-session)
};

// Ids come from a file (or the env); keep them to a safe, printable shape.
inline bool validDeviceId(const std::string &s) {
  if (s.empty() || s.size() > 128) return false;
  for (unsigned char c : s)
    if (!(std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == ':')) return false;
  return true;
}

inline std::string randomDeviceId() {
  unsigned char b[8];
  if (RAND_bytes(b, sizeof b) != 1) {
    std::random_device rd; // OS entropy; RAND_bytes failing is not expected
    for (auto &x : b) x = static_cast<unsigned char>(rd());
  }
  static const char *hex = "0123456789abcdef";
  std::string s = "desktop-";
  for (unsigned char x : b) { s += hex[x >> 4]; s += hex[x & 15]; }
  return s;
}

// Parse device.json; false on anything not exactly the expected shape (typed reads only).
inline bool parseDeviceFile(const std::string &bytes, DeviceId &out) {
  const nlohmann::json j = nlohmann::json::parse(bytes, nullptr, false);
  if (!j.is_object()) return false;
  auto id = j.find("id");
  if (id == j.end() || !id->is_string() || !validDeviceId(id->get<std::string>())) return false;
  out.id = id->get<std::string>();
  out.previous.clear();
  auto prev = j.find("previous");
  if (prev != j.end() && prev->is_array())
    for (const auto &p : *prev)
      if (p.is_string() && validDeviceId(p.get<std::string>()) && p.get<std::string>() != out.id)
        out.previous.push_back(p.get<std::string>());
  return true;
}

inline std::string serializeDeviceFile(const DeviceId &d) {
  return nlohmann::json{{"v", 1}, {"id", d.id}, {"previous", d.previous}}.dump() + "\n";
}

// Write via a 0600 temp file + fsync + rename: a crash leaves the old file or the new one.
inline bool writeFileAtomic0600(const std::string &path, const std::string &data) {
  const std::string tmp = path + ".tmp." + std::to_string(static_cast<long>(::getpid()));
  const int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0) return false;
  ::fchmod(fd, 0600);
  size_t off = 0;
  bool ok = true;
  while (off < data.size()) {
    const ssize_t n = ::write(fd, data.data() + off, data.size() - off);
    if (n <= 0) { ok = false; break; }
    off += static_cast<size_t>(n);
  }
  if (ok && ::fsync(fd) != 0) ok = false;
  if (::close(fd) != 0) ok = false;
  if (ok && std::rename(tmp.c_str(), path.c_str()) != 0) ok = false;
  if (!ok) std::remove(tmp.c_str());
  return ok;
}

// Load <dir>/device.json, or generate + persist a fresh id. existingInstall = the data dir
// already held this install's data (runs.db / pair.key) before any id was saved: that data
// was authored as "perun-desktop", so it is recorded in `previous`. A missing, unreadable or
// corrupt file means a new id (never a crash); a write failure keeps the id for this session.
inline DeviceId loadOrCreateDeviceId(const std::string &dir, bool existingInstall) {
  const std::string path = dir + "/device.json";
  DeviceId d;
  {
    std::ifstream in(path, std::ios::binary);
    if (in) {
      std::string bytes(4096, '\0');
      in.read(&bytes[0], static_cast<std::streamsize>(bytes.size()));
      bytes.resize(static_cast<size_t>(in.gcount()));
      if (parseDeviceFile(bytes, d)) return d;
    }
  }
  d = DeviceId{};
  d.id = randomDeviceId();
  d.created = true;
  if (existingInstall) d.previous.push_back(kLegacyDesktopId);
  d.persisted = writeFileAtomic0600(path, serializeDeviceFile(d));
  return d;
}

// Ownership of local data (who wrote this annotation): the current id or an earlier one of
// this install. NOT for catch-up self-filtering - only the current id is "self" on the wire.
inline bool isOwnAuthor(const DeviceId &d, const std::string &author) {
  if (author.empty()) return false;
  return author == d.id ||
         std::find(d.previous.begin(), d.previous.end(), author) != d.previous.end();
}

} // namespace perun
