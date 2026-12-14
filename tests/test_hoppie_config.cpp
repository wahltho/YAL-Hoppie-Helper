#include "HoppieConfig.h"

#include <atomic>
#include <chrono>
#include <cerrno>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <membership.h>
#include <sys/acl.h>
#endif
#endif

namespace {

namespace fs = std::filesystem;
using yal::FileKind;
using yal::Network;
using yal::ParseProviderPrefs;
using yal::SerializeProviderPrefs;

int checks = 0;
int groups = 0;
int skipped = 0;

#define CHECK(condition) do { \
    ++checks; \
    if (!(condition)) throw std::runtime_error(std::string("check failed at line ") + \
                                              std::to_string(__LINE__) + ": " #condition); \
} while (false)

void Group(const char* name, const std::function<void()>& test) {
    test();
    ++groups;
    std::cout << "PASS " << name << '\n';
}

void Invalid(const std::string& text, const char* error = nullptr) {
    const auto config = ParseProviderPrefs(text);
    CHECK(config.selected);
    CHECK(!config.valid);
    CHECK(!config.error.empty());
    if (error) CHECK(config.error == error);
}

void Throws(const std::function<void()>& action) {
    bool caught = false;
    try { action(); } catch (const std::invalid_argument&) { caught = true; }
    CHECK(caught);
}

void Fixture(const fs::path& path, const std::string& text) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file.write(text.data(), static_cast<std::streamsize>(text.size()));
    file.close();
    CHECK(!file.fail());
}

void Contents(const fs::path& path, const std::string& expected) {
    const auto read = yal::ReadPrefsFile(path.u8string());
    CHECK(read.kind == FileKind::Regular);
    CHECK(read.error.empty());
    CHECK(read.text == expected);
}

void InvalidFile(const fs::path& path) {
    const auto read = yal::ReadPrefsFile(path.u8string());
    CHECK(read.kind == FileKind::Invalid);
    CHECK(read.text.empty());
    CHECK(!read.error.empty());
}

void FailedWrite(const fs::path& path, const std::string& replacement = "replacement") {
    std::string error;
    CHECK(!yal::WritePrefsAtomic(path.u8string(), replacement, &error));
    CHECK(!error.empty());
}

void ParserTests() {
    Group("defaults and updater-only source exclusion", [] {
        for (const auto& text : std::vector<std::string>{
                 "", "# network=SAYINTENTIONS\n;logon=secret\n", "unknown=whatever\n",
                 "update_enabled=1\nupdate_source=abc\nupdate_exclude=xyz\n",
                 "update_window_left=120\nupdate_window_top=240\n",
                 "debug_level=nothing\npoll_fast=maybe\n", "logon\n"}) {
            const auto c = ParseProviderPrefs(text);
            CHECK(!c.selected);
            CHECK(c.valid);
            CHECK(!c.modern);
            CHECK(c.network == Network::Hoppie);
            CHECK(c.error.empty());
        }
        CHECK(std::string(yal::NetworkName(Network::Hoppie)) == "HOPPIE");
        CHECK(std::string(yal::NetworkName(Network::SayIntentions)) == "SAYINTENTIONS");
        CHECK(std::string(yal::NetworkName(static_cast<Network>(99))) == "UNKNOWN");
    });
    Group("legacy keys, quotes, case and source activation", [] {
        for (const auto& text : std::vector<std::string>{
                 "logon=old-key", " LOGON = ' old-key ' \r\n",
                 "logon=\"old-key\"\n", "logon=old-key\nnetwork=HOPPIE\n",
                 "logon=old-key\r"}) {
            const auto c = ParseProviderPrefs(text);
            CHECK(c.selected);
            CHECK(c.valid);
            CHECK(c.ActiveKey() == "old-key");
            CHECK(c.siKey.empty());
        }
        for (const auto& text : std::vector<std::string>{
                 "debug_level=2", "debug_level=' 2 '", "debug_level=-20",
                 "debug_level=2suffix", "poll_fast=true", "poll_fast=NO",
                 "poll_fast=on", "poll_fast=-2", "poll_fast=0suffix", "callsign="}) {
            const auto c = ParseProviderPrefs(text);
            CHECK(c.selected);
            CHECK(!c.valid);
            CHECK(!c.modern);
            CHECK(c.error == "PREFS_EMPTY_ACTIVE_KEY");
        }
        for (const auto& line : std::vector<std::string>{
                 "debug_level=2\n", "poll_fast=false\n", "callsign=DLH3210\n"}) {
            CHECK(ParseProviderPrefs(line + "logon=old-key\n").valid);
        }
        Invalid("logon=", "PREFS_EMPTY_ACTIVE_KEY");
        Invalid("logon= ' ' \n", "PREFS_EMPTY_ACTIVE_KEY");
    });
    Group("SI key byte grammar and exact length boundaries", [] {
        CHECK(!yal::ValidSiKey(""));
        CHECK(yal::ValidSiKey("a"));
        CHECK(yal::ValidSiKey(std::string(256, 'x')));
        CHECK(!yal::ValidSiKey(std::string(257, 'x')));
        for (unsigned int byte = 0; byte <= 255; ++byte) {
            const bool expected = byte >= 0x21 && byte <= 0x7e &&
                                  byte != '\\' && byte != '\'' && byte != '"';
            CHECK(yal::ValidSiKey(std::string(1, static_cast<char>(byte))) == expected);
        }
    });
    Group("modern providers, raw SI and coherent key selection", [] {
        const auto c = ParseProviderPrefs("network=SAYINTENTIONS\r\n"
                                         "hoppie_logon=stored-hoppie\r\n"
                                         "si_logon=si#;=+/?&%key\r\nlogon=\r\n");
        CHECK(c.selected && c.valid && c.modern);
        CHECK(c.network == Network::SayIntentions);
        CHECK(c.siKey == "si#;=+/?&%key");
        CHECK(c.ActiveKey() == c.siKey);
        CHECK(c.hoppieKey == "stored-hoppie");
        CHECK(ParseProviderPrefs("network=SAYINTENTIONS\nsi_logon=key").valid);
        const auto h = ParseProviderPrefs("network=HOPPIE\nhoppie_logon=hk\n"
                                         "logon=hk\nsi_logon=sk\n");
        CHECK(h.selected && h.valid && h.modern);
        CHECK(h.ActiveKey() == "hk");
        CHECK(ParseProviderPrefs("hoppie_logon=hk\n").valid);
        CHECK(ParseProviderPrefs("network=HOPPIE\nlogon=old\nsi_logon=\n").valid);
        CHECK(ParseProviderPrefs("network=SAYINTENTIONS\nsi_logon=key\n").ActiveKey() == "key");
    });
    Group("strict SI rejection without trim, quotes or repair", [] {
        for (const auto& key : std::vector<std::string>{
                 " key", "key ", "\tkey", "key\t", "'key'", "\"key\"",
                 "key\\suffix", std::string("key\0suffix", 10), "key\r",
                 std::string("key\xc3\xa4"), std::string(257, 'x')}) {
            const auto c = ParseProviderPrefs("network=SAYINTENTIONS\nsi_logon=" + key);
            CHECK(c.siKey == key);
            CHECK(c.selected && c.modern && !c.valid);
            CHECK(c.error == "PREFS_INVALID_SI_KEY");
            CHECK(c.error.find(key) == std::string::npos);
        }
        Invalid("logon=hk\nsi_logon= bad\n", "PREFS_INVALID_SI_KEY");
    });
    Group("invalid providers, empty active keys and no cross-provider fallback", [] {
        for (const auto& value : std::vector<std::string>{"", "si", "sayintentions", "OTHER", "'HOPPIE'"}) {
            Invalid("network=" + value + "\nlogon=old\n", "PREFS_UNKNOWN_NETWORK");
        }
        Invalid("network=HOPPIE\nhoppie_logon=\nsi_logon=si\n", "PREFS_EMPTY_ACTIVE_KEY");
        Invalid("network=SAYINTENTIONS\nhoppie_logon=hk\nsi_logon=\nlogon=\n",
                "PREFS_EMPTY_ACTIVE_KEY");
        Invalid("network\nlogon=old\n", "PREFS_MISSING_EQUALS");
        Invalid("si_logon\nlogon=old\n", "PREFS_MISSING_EQUALS");
        Invalid("hoppie_logon\nlogon=old\n", "PREFS_MISSING_EQUALS");
        Invalid(std::string("logon=good\0hidden", 17), "PREFS_INVALID_HOPPIE_KEY");
    });
    Group("duplicate fields and alias conflicts fail closed", [] {
        for (const auto& field : std::vector<std::string>{"network", "logon", "hoppie_logon", "si_logon"}) {
            const auto value = field == "network" ? "HOPPIE" : "key";
            Invalid(field + "=" + value + "\n" + field + "=" + value + "\n",
                    "PREFS_DUPLICATE_FIELD");
        }
        Invalid("logon=one\n LOGON =two\n", "PREFS_DUPLICATE_FIELD");
        Invalid("hoppie_logon=new\nlogon=old\n", "PREFS_CONFLICTING_ALIAS");
        Invalid("hoppie_logon=\nlogon=old\n", "PREFS_CONFLICTING_ALIAS");
        Invalid("network=SAYINTENTIONS\nsi_logon=si\nlogon=old\n", "PREFS_CONFLICTING_ALIAS");
        Invalid("network=SAYINTENTIONS\nhoppie_logon=old\nsi_logon=si\nlogon=old\n",
                "PREFS_CONFLICTING_ALIAS");
        CHECK(ParseProviderPrefs("logon= ' key ' \nhoppie_logon=key\n").valid);
    });
    Group("parser and serializer size bounds", [] {
        const std::string full = "logon=hk\n#" + std::string(yal::kMaxPrefsBytes - 10, 'x');
        CHECK(full.size() == yal::kMaxPrefsBytes);
        CHECK(ParseProviderPrefs(full).valid);
        Invalid(full + "x", "PREFS_TOO_LARGE");
        Throws([&] { SerializeProviderPrefs(full + "x", Network::Hoppie, "hk", ""); });
        Throws([&] { SerializeProviderPrefs(full, Network::Hoppie, "hk", ""); });
    });
    Group("canonical explicit migration preserves unrelated lines", [] {
        const std::string unrelated = "# preserved\r\nupdate_source=/source=a\r\n"
                                      ";logon=not-a-field\nupdate_window_left=10\n"
                                      "unknown = ' value '";
        const std::string old = "logon='old'\r\n" + unrelated + "\n"
                                "network=UNKNOWN\nsi_logon=old\nhoppie_logon=other\nlogon=duplicate\n";
        const auto saved = SerializeProviderPrefs(old, Network::SayIntentions, "hoppie", "si");
        CHECK(saved == unrelated + "\nnetwork=SAYINTENTIONS\nhoppie_logon=hoppie\n"
                                  "si_logon=si\nlogon=\n");
        const auto c = ParseProviderPrefs(saved);
        CHECK(c.selected && c.valid && c.modern);
        CHECK(c.hoppieKey == "hoppie" && c.siKey == "si");
        CHECK(SerializeProviderPrefs(saved, Network::SayIntentions, "hoppie", "si") == saved);
        const auto h = SerializeProviderPrefs(saved, Network::Hoppie, "hoppie", "si");
        CHECK(h == unrelated + "\nnetwork=HOPPIE\nhoppie_logon=hoppie\nsi_logon=si\nlogon=hoppie\n");
        CHECK(ParseProviderPrefs(h).ActiveKey() == "hoppie");
        CHECK(SerializeProviderPrefs("network\nsi_logon\nhoppie_logon\nlogon\n",
                                     Network::Hoppie, "hk", "") ==
              "network=HOPPIE\nhoppie_logon=hk\nsi_logon=\nlogon=hk\n");
        CHECK(SerializeProviderPrefs("unknown=1", Network::Hoppie, "hk", "").find("unknown=1\n") == 0);
    });
    Group("serializer rejection and durable credential clear", [] {
        for (const auto network : {Network::Hoppie, Network::SayIntentions}) {
            const auto cleared = SerializeProviderPrefs("", network, "", "");
            const auto c = ParseProviderPrefs(cleared);
            CHECK(c.selected && c.modern && !c.valid);
            CHECK(c.network == network);
            CHECK(c.error == "PREFS_EMPTY_ACTIVE_KEY");
        }
        Throws([] { SerializeProviderPrefs("", static_cast<Network>(99), "hk", "si"); });
        for (const auto& key : std::vector<std::string>{" key", "key ", "\"key\"", "x\ny", "x\ry",
                                                       std::string("x\0y", 3)}) {
            Throws([&] { SerializeProviderPrefs("", Network::Hoppie, key, "si"); });
        }
        for (const auto& key : std::vector<std::string>{" key", "key ", "'key'", "x\\y", std::string(257, 'x')}) {
            Throws([&] { SerializeProviderPrefs("", Network::Hoppie, "hk", key); });
        }
        Throws([] { SerializeProviderPrefs(std::string("#\0x", 3), Network::Hoppie, "hk", "si"); });
    });
}

void FileTests(const fs::path& root) {
    Group("absent vs regular vs invalid files and path errors", [&] {
        for (const auto& path : {root / "absent", root / "missing-parent" / "file"}) {
            const auto result = yal::ReadPrefsFile(path.u8string());
            CHECK(result.kind == FileKind::Absent);
            CHECK(result.text.empty() && result.error.empty());
        }
        InvalidFile(root);
        const auto path = root / "read-file";
        Fixture(path, "");
        Contents(path, "");
        const std::string binary("first\0last\n", 11);
        Fixture(path, binary);
        Contents(path, binary);
        InvalidFile(path / "child");
        CHECK(yal::ReadPrefsFile("").kind == FileKind::Invalid);
        CHECK(yal::ReadPrefsFile(std::string("x\0y", 3)).kind == FileKind::Invalid);
        FailedWrite(fs::path{});
        FailedWrite(root / "missing-parent" / "file");
        FailedWrite(root / ".");
        FailedWrite(root / "..");
        FailedWrite(root);
    });
    Group("bounded full reads and no partial oversized results", [&] {
        const auto path = root / "large";
        const std::string text(yal::kMaxPrefsBytes, 'x');
        std::string error = "stale error";
        CHECK(yal::WritePrefsAtomic(path.u8string(), text, &error));
        CHECK(error.empty());
        Contents(path, text);
        FailedWrite(path, text + "x");
        Contents(path, text);
        Fixture(path, text + "x");
        const auto read = yal::ReadPrefsFile(path.u8string());
        CHECK(read.kind == FileKind::Invalid);
        CHECK(read.error == "PREFS_TOO_LARGE");
        CHECK(read.text.empty());
    });
    Group("atomic create and replacement including empty contents", [&] {
        const auto path = root / "atomic";
        std::string error;
        CHECK(yal::WritePrefsAtomic(path.u8string(), "original", &error));
        CHECK(error.empty());
        Contents(path, "original");
        CHECK(yal::WritePrefsAtomic(path.u8string(), "replacement", nullptr));
        Contents(path, "replacement");
        CHECK(!fs::exists(fs::path(path.u8string() + ".tmp")));
        CHECK(yal::WritePrefsAtomic(path.u8string(), "", &error));
        Contents(path, "");
        CHECK(error.empty());
    });
    Group("pre-existing regular and directory stages are never overwritten", [&] {
        const auto path = root / "staged";
        const auto stage = root / "staged.tmp";
        Fixture(path, "target");
        Fixture(stage, "foreign stage");
        FailedWrite(path);
        Contents(path, "target");
        Contents(stage, "foreign stage");
        fs::remove(stage);
        fs::create_directory(stage);
        FailedWrite(path);
        Contents(path, "target");
        CHECK(fs::is_directory(stage));
        fs::remove(stage);
        CHECK(yal::WritePrefsAtomic(path.u8string(), "recovered", nullptr));
        Contents(path, "recovered");
    });

    std::error_code symlinkError;
    const auto original = root / "symlink-original";
    const auto link = root / "symlink";
    Fixture(original, "not changed");
    fs::create_symlink(original.filename(), link, symlinkError);
    if (symlinkError) {
        ++skipped;
        std::cout << "SKIP symlink tests: creation unavailable\n";
    } else {
        Group("reader follows file symlinks; writer rejects all symlink leaves", [&] {
            Contents(link, "not changed");
            FailedWrite(link);
            CHECK(fs::is_symlink(fs::symlink_status(link)));
            Contents(original, "not changed");
            fs::remove(link);
            fs::create_symlink("nonexistent", link);
            InvalidFile(link);
            FailedWrite(link);
            CHECK(fs::is_symlink(fs::symlink_status(link)));
            CHECK(!fs::exists(root / "nonexistent"));
            InvalidFile(link / "child");
            fs::remove(link);
            fs::create_directory_symlink(root, link);
            InvalidFile(link);
            FailedWrite(link);
            CHECK(fs::is_directory(root));
        });
        Group("symlink and dangling staging leaves are rejected without damage", [&] {
            const auto path = root / "stage-link-target";
            const auto stage = root / "stage-link-target.tmp";
            Fixture(path, "target");
            fs::create_symlink(original.filename(), stage);
            FailedWrite(path);
            CHECK(fs::is_symlink(fs::symlink_status(stage)));
            Contents(original, "not changed");
            Contents(path, "target");
            fs::remove(stage);
            fs::create_symlink("nonexistent", stage);
            FailedWrite(path);
            CHECK(fs::is_symlink(fs::symlink_status(stage)));
            CHECK(!fs::exists(root / "nonexistent"));
            Contents(path, "target");
        });
    }
#ifndef _WIN32
    Group("in-place same-size mutation within one mtime second rejects the read", [&] {
        const auto path = root / "same-second-mutation";
        const std::string original(32768, 'a');
        const std::string replacement(32768, 'b');
        Fixture(path, original);
        timespec times[2]{};
        times[0].tv_nsec = UTIME_OMIT;
        times[1].tv_sec = 1700000000;
        times[1].tv_nsec = 100000000;
        CHECK(::utimensat(AT_FDCWD, path.c_str(), times, 0) == 0);
        struct stat before{};
        CHECK(::stat(path.c_str(), &before) == 0);
        CHECK(S_ISREG(before.st_mode));
#ifdef __APPLE__
        const auto beforeMtime = before.st_mtimespec;
#else
        const auto beforeMtime = before.st_mtim;
#endif
        CHECK(beforeMtime.tv_sec == times[1].tv_sec);
        CHECK(beforeMtime.tv_nsec == times[1].tv_nsec);

        int controlCalls = 0;
        const auto control = yal::testing::ReadPrefsFileWithFirstChunkHook(path.u8string(),
            [](void* context) { ++*static_cast<int*>(context); }, &controlCalls);
        CHECK(controlCalls == 1);
        CHECK(control.kind == FileKind::Regular && control.text == original && control.error.empty());

        struct Mutation {
            fs::path path;
            const std::string& replacement;
            int calls = 0;
        } mutation{path, replacement};
        const auto result = yal::testing::ReadPrefsFileWithFirstChunkHook(path.u8string(),
            [](void* context) {
                auto& state = *static_cast<Mutation*>(context);
                ++state.calls;
                // Open without truncation or replacement, retaining inode and size.
                const int fd = ::open(state.path.c_str(), O_WRONLY | O_CLOEXEC);
                CHECK(fd >= 0);
                std::size_t offset = 0;
                while (offset < state.replacement.size()) {
                    const auto written = ::pwrite(fd, state.replacement.data() + offset,
                                                   state.replacement.size() - offset,
                                                   static_cast<off_t>(offset));
                    if (written < 0 && errno == EINTR) continue;
                    if (written <= 0) {
                        ::close(fd);
                        throw std::runtime_error("cannot mutate in-place fixture");
                    }
                    offset += static_cast<std::size_t>(written);
                }
                timespec updated[2]{};
                updated[0].tv_nsec = UTIME_OMIT;
                updated[1].tv_sec = 1700000000;
                updated[1].tv_nsec = 200000000;
                const int stamped = ::futimens(fd, updated);
                const int closed = ::close(fd);
                CHECK(stamped == 0);
                CHECK(closed == 0);
            }, &mutation);
        struct stat after{};
        CHECK(::stat(path.c_str(), &after) == 0);
        CHECK(S_ISREG(after.st_mode));
        CHECK(before.st_ino == after.st_ino && before.st_dev == after.st_dev);
        CHECK(before.st_size == after.st_size);
#ifdef __APPLE__
        const auto afterMtime = after.st_mtimespec;
#else
        const auto afterMtime = after.st_mtim;
#endif
        CHECK(beforeMtime.tv_sec == afterMtime.tv_sec);
        CHECK(beforeMtime.tv_nsec != afterMtime.tv_nsec);
        CHECK(afterMtime.tv_nsec == 200000000);
        CHECK(mutation.calls == 1);
        CHECK(result.kind == FileKind::Invalid);
        CHECK(result.error == "PREFS_INCOMPLETE_READ");
        CHECK(result.text.empty());
        Contents(path, replacement);
    });
    Group("nonregular FIFO leaves are rejected without blocking", [&] {
        const auto fifo = root / "fifo";
        CHECK(::mkfifo(fifo.c_str(), 0600) == 0);
        InvalidFile(fifo);
        FailedWrite(fifo);
        const auto target = root / "fifo-stage";
        CHECK(::mkfifo((root / "fifo-stage.tmp").c_str(), 0600) == 0);
        FailedWrite(target);
        CHECK(!fs::exists(target));
    });
    Group("private POSIX permissions independent of umask and prior mode", [&] {
        const auto path = root / "private";
        const auto oldMask = ::umask(0777);
        const bool saved = yal::WritePrefsAtomic(path.u8string(), "private-key", nullptr);
        ::umask(oldMask);
        CHECK(saved);
        struct stat status{};
        CHECK(::stat(path.c_str(), &status) == 0);
        CHECK((status.st_mode & 0777) == 0600);
        CHECK(::chmod(path.c_str(), 0644) == 0);
        CHECK(yal::WritePrefsAtomic(path.u8string(), "new-private-key", nullptr));
        CHECK(::stat(path.c_str(), &status) == 0);
        CHECK((status.st_mode & 0777) == 0600);
    });
#ifdef __APPLE__
    Group("macOS inherited extended ACLs do not survive secret-file creation", [&] {
        const auto directory = root / "acl-parent";
        fs::create_directory(directory);
        uuid_t user{};
        CHECK(::mbr_uid_to_uuid(::getuid(), user) == 0);
        acl_t acl = ::acl_init(1);
        CHECK(acl != nullptr);
        acl_entry_t entry{};
        CHECK(::acl_create_entry(&acl, &entry) == 0);
        CHECK(::acl_set_tag_type(entry, ACL_EXTENDED_ALLOW) == 0);
        CHECK(::acl_set_qualifier(entry, user) == 0);
        acl_permset_t perms{};
        CHECK(::acl_get_permset(entry, &perms) == 0);
        CHECK(::acl_add_perm(perms, ACL_READ_DATA) == 0);
        acl_flagset_t flags{};
        CHECK(::acl_get_flagset_np(entry, &flags) == 0);
        CHECK(::acl_add_flag_np(flags, ACL_ENTRY_FILE_INHERIT) == 0);
        const int installed = ::acl_set_file(directory.c_str(), ACL_TYPE_EXTENDED, acl);
        ::acl_free(acl);
        CHECK(installed == 0);
        const auto inherited = directory / "inherited";
        Fixture(inherited, "empty fixture");
        acl = ::acl_get_file(inherited.c_str(), ACL_TYPE_EXTENDED);
        CHECK(acl != nullptr);
        const int hasEntry = ::acl_get_entry(acl, ACL_FIRST_ENTRY, &entry);
        ::acl_free(acl);
        CHECK(hasEntry == 0);
        const auto target = directory / "private";
        CHECK(yal::WritePrefsAtomic(target.u8string(), "private-key", nullptr));
        errno = 0;
        acl = ::acl_get_file(target.c_str(), ACL_TYPE_EXTENDED);
        if (acl) {
            const int privateEntry = ::acl_get_entry(acl, ACL_FIRST_ENTRY, &entry);
            ::acl_free(acl);
            CHECK(privateEntry == -1);
        } else {
            // macOS may report an absent ACL attribute as ENOENT even though
            // the file itself exists. Contents() checks that separately.
            CHECK(errno == ENOENT);
        }
        Contents(target, "private-key");
    });
#endif
    if (::geteuid() == 0) {
        ++skipped;
        std::cout << "SKIP permission failure tests: privileged process\n";
    } else {
        Group("permission failures are invalid, not absent", [&] {
            const auto path = root / "unreadable";
            Fixture(path, "secret");
            CHECK(::chmod(path.c_str(), 0000) == 0);
            const auto read = yal::ReadPrefsFile(path.u8string());
            const int restored = ::chmod(path.c_str(), 0600);
            CHECK(restored == 0);
            CHECK(read.kind == FileKind::Invalid && read.text.empty() && !read.error.empty());
            const auto dir = root / "unwritable";
            fs::create_directory(dir);
            CHECK(::chmod(dir.c_str(), 0500) == 0);
            std::string error;
            const bool saved = yal::WritePrefsAtomic((dir / "file").u8string(), "data", &error);
            const int restoredDir = ::chmod(dir.c_str(), 0700);
            CHECK(restoredDir == 0);
            CHECK(!saved && !error.empty());
            CHECK(!fs::exists(dir / "file"));
        });
    }
    Group("injected short write preserves target and removes owned stage", [&] {
        const auto path = root / "write-failure";
        Fixture(path, "original");
        struct rlimit oldLimit{};
        CHECK(::getrlimit(RLIMIT_FSIZE, &oldLimit) == 0);
        struct rlimit limited = oldLimit;
        limited.rlim_cur = 1024;
        const auto oldSignal = std::signal(SIGXFSZ, SIG_IGN);
        CHECK(oldSignal != SIG_ERR);
        CHECK(::setrlimit(RLIMIT_FSIZE, &limited) == 0);
        std::string error;
        const bool saved = yal::WritePrefsAtomic(path.u8string(), std::string(4096, 'x'), &error);
        const int restored = ::setrlimit(RLIMIT_FSIZE, &oldLimit);
        std::signal(SIGXFSZ, oldSignal);
        CHECK(restored == 0);
        CHECK(!saved);
        CHECK(error == "PREFS_WRITE_FAILED");
        Contents(path, "original");
        CHECK(!fs::exists(root / "write-failure.tmp"));
        CHECK(yal::WritePrefsAtomic(path.u8string(), "recovered", nullptr));
        Contents(path, "recovered");
    });
#else
    Group("Windows replacement has a protected current-user-only DACL", [&] {
        const auto path = root / "private";
        CHECK(yal::WritePrefsAtomic(path.u8string(), "private-key", nullptr));
        DWORD required = 0;
        GetFileSecurityW(path.c_str(), DACL_SECURITY_INFORMATION, nullptr, 0, &required);
        CHECK(required != 0);
        std::vector<unsigned char> buffer(required);
        CHECK(GetFileSecurityW(path.c_str(), DACL_SECURITY_INFORMATION,
                               buffer.data(), required, &required));
        SECURITY_DESCRIPTOR_CONTROL control{};
        DWORD revision = 0;
        CHECK(GetSecurityDescriptorControl(buffer.data(), &control, &revision));
        CHECK((control & SE_DACL_PROTECTED) != 0);
        BOOL present = FALSE;
        BOOL defaulted = FALSE;
        ACL* dacl = nullptr;
        CHECK(GetSecurityDescriptorDacl(buffer.data(), &present, &dacl, &defaulted));
        CHECK(present && dacl && dacl->AceCount == 1);
        HANDLE token = nullptr;
        CHECK(OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token));
        DWORD bytes = 0;
        GetTokenInformation(token, TokenUser, nullptr, 0, &bytes);
        std::vector<unsigned char> user(bytes);
        const bool readUser = GetTokenInformation(token, TokenUser, user.data(), bytes, &bytes) != FALSE;
        CloseHandle(token);
        CHECK(readUser);
        void* ace = nullptr;
        CHECK(GetAce(dacl, 0, &ace));
        const auto allowed = static_cast<ACCESS_ALLOWED_ACE*>(ace);
        CHECK(allowed->Header.AceType == ACCESS_ALLOWED_ACE_TYPE);
        CHECK(EqualSid(&allowed->SidStart, reinterpret_cast<TOKEN_USER*>(user.data())->User.Sid));
    });
    Group("Windows persistent sharing lock fails without changing the target", [&] {
        const auto path = root / "locked-replacement";
        CHECK(yal::WritePrefsAtomic(path.u8string(), "original", nullptr));
        HANDLE lock = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        CHECK(lock != INVALID_HANDLE_VALUE);
        std::string error;
        const auto start = std::chrono::steady_clock::now();
        const bool changed = yal::WritePrefsAtomic(path.u8string(), "replacement", &error);
        CloseHandle(lock);
        CHECK(!changed);
        CHECK(error == "PREFS_REPLACE_FAILED");
        CHECK(std::chrono::steady_clock::now() - start < std::chrono::seconds(2));
        Contents(path, "original");
        CHECK(!fs::exists(fs::path(path.wstring() + L".tmp")));
    });
#endif
    Group("concurrent atomic reader observes only complete old or new text", [&] {
        const auto path = root / "concurrent";
        const std::string a(32768, 'a');
        const std::string b(32768, 'b');
        CHECK(yal::WritePrefsAtomic(path.u8string(), a, nullptr));
        std::atomic<bool> done{false};
        std::atomic<bool> writeOk{true};
        std::string writeError;
        unsigned long nativeError = 0;
        std::thread writer([&] {
            for (int i = 0; i < 64; ++i) {
                if (!yal::WritePrefsAtomic(path.u8string(), i % 2 == 0 ? b : a, &writeError)) {
#ifdef _WIN32
                    nativeError = GetLastError();
#else
                    nativeError = static_cast<unsigned long>(errno);
#endif
                    writeOk.store(false);
                    break;
                }
            }
            done.store(true);
        });
        bool readOk = true;
        int reads = 0;
        do {
            const auto result = yal::ReadPrefsFile(path.u8string());
            readOk = readOk && result.kind == FileKind::Regular && result.error.empty() &&
                     (result.text == a || result.text == b);
            ++reads;
        } while (!done.load());
        writer.join();
        if (!writeOk.load()) std::cerr << "Concurrent writer: " << writeError
                                      << ", native error " << nativeError << '\n';
        CHECK(writeOk.load());
        CHECK(readOk);
        CHECK(reads > 0);
    });
}

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) {
        std::cerr << "Usage: test_hoppie_config <external-fixture-parent-directory>\n";
        return 2;
    }
    fs::path root;
    try {
        const auto parent = fs::u8path(argv[1]);
        if (!parent.is_absolute() || !fs::is_directory(parent)) {
            throw std::runtime_error("fixture parent must be an existing absolute directory");
        }
        const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
        root = parent / ("config-fixtures-" + std::to_string(nonce));
        if (!fs::create_directory(root)) throw std::runtime_error("cannot create unique fixture directory");
        ParserTests();
        FileTests(root);
        fs::remove_all(root);
        std::cout << "PASS " << groups << " groups, " << checks << " checks; " << skipped << " skipped\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "FAIL " << exception.what() << '\n';
        if (!root.empty()) std::cerr << "Retained fixtures: " << root.u8string() << '\n';
        return 1;
    }
}
