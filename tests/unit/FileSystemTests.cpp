// Tests of FileSystemImpl (the SD card on a host directory) against FatFS semantics.
#include "storage/CardSeed.h"
#include "storage/FileSystemImpl.h"
#include "platform/Log.h"

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

namespace
{
int failures = 0;
int checks = 0;

#define CHECK(cond)                                                                                \
    do                                                                                             \
    {                                                                                              \
        ++checks;                                                                                  \
        if (!(cond))                                                                               \
        {                                                                                          \
            ++failures;                                                                            \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);                   \
        }                                                                                          \
    } while (0)

#define CHECK_EQ(a, b)                                                                             \
    do                                                                                             \
    {                                                                                              \
        ++checks;                                                                                  \
        auto va = (a);                                                                             \
        auto vb = (b);                                                                             \
        if (!(va == vb))                                                                           \
        {                                                                                          \
            ++failures;                                                                            \
            std::ostringstream os;                                                                 \
            os << "'" << va << "' != '" << vb << "'";                                              \
            std::fprintf(stderr, "FAIL %s:%d: %s == %s: %s\n", __FILE__, __LINE__, #a, #b,         \
                         os.str().c_str());                                                        \
        }                                                                                          \
    } while (0)

using FS = FileSystem;

std::string makeTempDir(const char* parent)
{
    const char* tmp = parent != nullptr ? parent : std::getenv("TMPDIR");
    std::string tmpl = std::string(tmp != nullptr ? tmp : "/tmp") + "/polypi-fs-XXXXXX";
    std::vector<char> buf(tmpl.begin(), tmpl.end());
    buf.push_back('\0');
    char* dir = ::mkdtemp(buf.data());
    return dir != nullptr ? std::string(dir) : std::string();
}

void rmTree(const std::string& path)
{
    std::string cmd = "rm -rf '" + path + "'";
    (void)std::system(cmd.c_str());
}

void writeHostFile(const std::string& path, const std::string& content)
{
    std::ofstream out(path, std::ios::binary);
    out << content;
}

std::string readHostFile(const std::string& path)
{
    std::ifstream in(path, std::ios::binary);
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

bool hostExists(const std::string& path)
{
    struct stat st;
    return ::stat(path.c_str(), &st) == 0;
}

std::vector<bool> mountEvents;
void onMount(bool state)
{
    mountEvents.push_back(state);
}

void sleepMs(int ms)
{
    std::this_thread::sleep_for(std::chrono::milliseconds(ms));
}

// ---------------------------------------------------------------- tests

void testRootChecks(const std::string& base)
{
    std::string why;
    CHECK(FileSystemImpl::isUsableRoot(base));
    CHECK(!FileSystemImpl::isUsableRoot(base + "/missing", &why));
    CHECK_EQ(why, std::string("does not exist"));
    writeHostFile(base + "/plain", "x");
    CHECK(!FileSystemImpl::isUsableRoot(base + "/plain", &why));
    CHECK_EQ(why, std::string("not a directory"));
    CHECK(!FileSystemImpl::isUsableRoot("", &why));
    std::string def = FileSystemImpl::defaultRoot();
    CHECK(!def.empty());
    // Never the PolyPI source tree.
    CHECK(!hostExists(def + "/CMakeLists.txt"));
}

void testNoCard(const std::string& base)
{
    FileSystemImpl fs;
    fs.init(base + "/card-later");
    CHECK(!fs.isSdCardInserted());
    CHECK(!fs.exists("/"));
    CHECK(!fs.mkdir(0, "x"));
    auto [ok, h] = fs.openFile("a.txt", FS::kWriteCreateNew);
    CHECK(!ok);
    CHECK(h == nullptr);
    CHECK_EQ(fs.createFilesList("/", 0, nullptr, 0, 1000), FS::kListError);

    // The directory appears (USB stick mounted): the card gets inserted, with the callback.
    mountEvents.clear();
    fs.setMountEventCallback(onMount);
    ::mkdir((base + "/card-later").c_str(), 0777);
    sleepMs(600);
    CHECK(fs.isSdCardInserted());
    CHECK_EQ(mountEvents.size(), size_t(1));
    CHECK(!mountEvents.empty() && mountEvents[0]);
}

void testPathsAndCase(FileSystemImpl& fs, const std::string& root)
{
    CHECK(fs.exists("/"));
    CHECK(fs.exists(""));
    CHECK(fs.mkdir(0, "/Projects"));
    CHECK(hostExists(root + "/Projects"));
    CHECK(fs.mkdir(0, "Projects")); // exists: still true (FR_EXIST is ignored)
    CHECK(fs.mkdir(0, "projects")); // same directory, other case
    CHECK(!hostExists(root + "/projects") || hostExists(root + "/Projects"));
    CHECK(!fs.mkdir(0, "/No/Parent")); // FatFS does not create parents
    CHECK(fs.mkdir(0, "/Projects/Song One"));

    CHECK(fs.exists("/Projects/Song One"));
    CHECK(fs.exists("projects/song one"));
    CHECK(fs.exists("PROJECTS\\SONG ONE"));
    CHECK(fs.exists("0:/Projects/./x/../Song One"));
    CHECK(fs.exists("/Projects/Song One/"));
    CHECK(!fs.exists("/Projects/Song Two"));
    {
        // On a case-insensitive host (macOS) the path keeps the asked case; it is the same entry.
        struct stat a, b;
        std::string hp = fs.hostPath("projects/SONG one");
        CHECK(::stat(hp.c_str(), &a) == 0 && ::stat((root + "/Projects/Song One").c_str(), &b) == 0 &&
              a.st_ino == b.st_ino);
        CHECK(fs.hostPath("/nothing").empty());
    }

    // A file created under another case of an existing directory lands in that directory.
    auto [ok, h] = fs.openFile("PROJECTS/song one/Pattern_01.mtp", FS::kWriteCreateNew);
    CHECK(ok);
    CHECK_EQ(fs.writeFile("abc", 3, h), 3);
    fs.closeFile(h);
    CHECK(hostExists(root + "/Projects/Song One/Pattern_01.mtp"));
    // ... and opening it again by any case finds the same file.
    auto [ok2, h2] = fs.openFile("/projects/SONG ONE/pattern_01.MTP", FS::kWriteCreateNew);
    CHECK(ok2);
    fs.closeFile(h2);
    CHECK_EQ(fs.getFileSize("/Projects/Song One/Pattern_01.mtp"), size_t(0));

    // Names FAT cannot hold are refused.
    CHECK(!fs.mkdir(0, "bad?name"));
    auto [ok3, h3] = fs.openFile("a:b.txt", FS::kWriteCreateNew);
    CHECK(!ok3);
    CHECK(h3 == nullptr);
}

void testFileIo(FileSystemImpl& fs)
{
    // kWriteCreateNew truncates, kWriteOpen keeps, kWriteAppend positions at the end.
    {
        auto [ok, h] = fs.openFile("/io.bin", FS::kWriteCreateNew);
        CHECK(ok);
        CHECK(fs.isFileOpen(h));
        CHECK_EQ(fs.writeFile("0123456789", 10, h), 10);
        CHECK_EQ(fs.getFileSize(h), size_t(10));
        CHECK_EQ(fs.getFileAvailable(h), size_t(0));
        fs.closeFile(h);
        CHECK(!fs.isFileOpen(h)); // freed slot
    }
    CHECK_EQ(fs.getFileSize("/io.bin"), size_t(10));
    CHECK_EQ(fs.getFileSize("/IO.BIN"), size_t(10));
    CHECK_EQ(fs.getFileSize("/missing.bin"), size_t(0));
    CHECK_EQ(fs.getFileSize("/Projects"), size_t(0));
    {
        auto [ok, h] = fs.openFile("/io.bin", FS::kWriteOpen);
        CHECK(ok);
        CHECK_EQ(fs.writeFile("ab", 2, h), 2);
        fs.closeFile(h);
        char buf[16]{};
        auto [ok2, r] = fs.openFile("/io.bin");
        CHECK(ok2);
        CHECK_EQ(fs.readFile(buf, sizeof(buf), r), 10);
        CHECK_EQ(std::string(buf, 10), std::string("ab23456789"));
        CHECK_EQ(fs.readFile(buf, sizeof(buf), r), 0); // EOF
        CHECK_EQ(fs.writeFile("x", 1, r), -1);        // read-only
        fs.closeFile(r);
    }
    {
        auto [ok, h] = fs.openFile("/io.bin", FS::kWriteAppend);
        CHECK(ok);
        CHECK_EQ(fs.getFileAvailable(h), size_t(0));
        CHECK_EQ(fs.writeFile("XY", 2, h), 2);
        CHECK_EQ(fs.getFileSize(h), size_t(12));
        // seek + endFile truncates at the pointer (f_truncate)
        CHECK(fs.seekFile(4, h));
        fs.endFile(h);
        CHECK_EQ(fs.getFileSize(h), size_t(4));
        // seeking past the end of a writable file expands it
        CHECK(fs.seekFile(8, h));
        CHECK_EQ(fs.getFileSize(h), size_t(8));
        fs.closeFile(h);
    }
    {
        auto [ok, r] = fs.openFile("/io.bin", FS::kRead);
        CHECK(ok);
        char c = 0;
        CHECK(fs.seekFile(2, r));
        CHECK_EQ(fs.getFileAvailable(r), size_t(6));
        CHECK(fs.seekFileCur(1, r));
        CHECK_EQ(fs.readFile(&c, 1, r), 1);
        CHECK_EQ(c, '3');
        CHECK(fs.seekFileCur(-2, r));
        CHECK_EQ(fs.readFile(&c, 1, r), 1);
        CHECK_EQ(c, '2');
        CHECK(fs.seekFileCur(0, r));
        CHECK(!fs.seekFileCur(-100, r));
        // read-only: the pointer stops at the end, the file does not grow
        CHECK(fs.seekFile(100, r));
        CHECK_EQ(fs.getFileSize(r), size_t(8));
        CHECK_EQ(fs.getFileAvailable(r), size_t(0));
        fs.closeFile(r);
    }
    // Missing files / directories cannot be opened for reading.
    auto [ok, h] = fs.openFile("/nothing.bin");
    CHECK(!ok);
    CHECK(h == nullptr);
    auto [ok2, h2] = fs.openFile("/Projects", FS::kRead);
    CHECK(!ok2);
    auto [ok3, h3] = fs.openFile("/Projects", FS::kWriteOpen);
    CHECK(!ok3);
    auto [ok4, h4] = fs.openFile("/NoDir/file.bin", FS::kWriteCreateNew);
    CHECK(!ok4);
    (void)h2;
    (void)h3;
    (void)h4;
    CHECK_EQ(fs.readFile(nullptr, 0, nullptr), -1);
    CHECK_EQ(fs.openFileCount(), 0);
}

void testHandles(FileSystemImpl& fs)
{
    // A caller-owned handle (SdStream): allocated on first open, reused, kept on failure and on
    // closeFile(..., false).
    FS::FileHandle handle = nullptr;
    auto [ok, h] = fs.openFile("/io.bin", FS::kRead, &handle);
    CHECK(ok);
    CHECK(handle != nullptr);
    CHECK(h == handle);
    fs.closeFile(handle, false);
    CHECK(!fs.isFileOpen(handle));
    auto [ok2, h2] = fs.openFile("/missing", FS::kRead, &handle);
    CHECK(!ok2);
    CHECK(h2 == handle); // still the same allocated handle
    auto [ok3, h3] = fs.openFile("/io.bin", FS::kRead, &handle);
    CHECK(ok3);
    CHECK(h3 == handle);
    // Opening again through the same handle closes what it had open.
    auto [ok4, h4] = fs.openFile("/io.bin", FS::kRead, &handle);
    CHECK(ok4);
    (void)h4;
    CHECK_EQ(fs.openFileCount(), 1);
    fs.closeFile(handle, true);
    CHECK_EQ(fs.openFileCount(), 0);

    // Pool of FF_FS_LOCK handles.
    std::vector<FS::FileHandle> open;
    for (int i = 0; i < FileSystemImpl::kMaxOpenFiles; ++i)
    {
        auto [o, hh] = fs.openFile("/io.bin", FS::kRead);
        CHECK(o);
        open.push_back(hh);
    }
    auto [over, hover] = fs.openFile("/io.bin", FS::kRead);
    CHECK(!over);
    CHECK(hover == nullptr);
    for (auto hh : open)
        fs.closeFile(hh);
    CHECK_EQ(fs.openFileCount(), 0);
}

void testLocking(FileSystemImpl& fs)
{
    auto [okW, w] = fs.openFile("/lock.bin", FS::kWriteCreateNew);
    CHECK(okW);
    auto [okR, r] = fs.openFile("/LOCK.bin", FS::kRead);
    CHECK(!okR); // writer holds it
    (void)r;
    auto [okW2, w2] = fs.openFile("/lock.bin", FS::kWriteOpen);
    CHECK(!okW2);
    (void)w2;
    CHECK(!fs.remove("/lock.bin"));
    CHECK(!fs.rename("/lock.bin", "/lock2.bin"));
    fs.closeFile(w);

    auto [ok1, r1] = fs.openFile("/lock.bin", FS::kRead);
    auto [ok2, r2] = fs.openFile("/lock.bin", FS::kRead);
    CHECK(ok1 && ok2); // many readers
    auto [okW3, w3] = fs.openFile("/lock.bin", FS::kWriteOpen);
    CHECK(!okW3);
    (void)w3;
    fs.closeFile(r1);
    fs.closeFile(r2);
    CHECK(fs.remove("/lock.bin"));
}

void testRenameRemove(FileSystemImpl& fs, const std::string& root)
{
    writeHostFile(root + "/a.txt", "a");
    writeHostFile(root + "/b.txt", "b");
    CHECK(!fs.rename("/a.txt", "/B.TXT")); // target exists (FR_EXIST)
    CHECK(fs.rename("/a.txt", "/A.TXT"));  // same entry, case change
    CHECK(fs.exists("/a.txt"));
    CHECK(fs.rename("/a.txt", "/Projects/moved.txt"));
    CHECK(hostExists(root + "/Projects/moved.txt"));
    CHECK(!fs.rename("/missing.txt", "/x.txt"));
    CHECK(!fs.rename("/b.txt", "/NoDir/x.txt"));
    CHECK(fs.rename("/Projects/Song One", "/Projects/Song 1")); // directories too
    CHECK(fs.exists("/Projects/Song 1/Pattern_01.mtp"));

    CHECK(!fs.remove("/Projects"));            // not empty
    CHECK(!fs.remove("/missing.txt"));
    CHECK(fs.remove("/B.txt"));
    CHECK(!hostExists(root + "/b.txt"));
    CHECK(fs.mkdir(0, "/empty"));
    CHECK(fs.remove("/EMPTY"));                // empty directory: like f_unlink
    CHECK(!fs.remove("/"));

    // removeOnlyDirFiles keeps the directory, removeDirWithFiles removes it too.
    CHECK(fs.mkdir(0, "/tree"));
    CHECK(fs.mkdir(0, "/tree/sub"));
    writeHostFile(root + "/tree/f1", "1");
    writeHostFile(root + "/tree/sub/f2", "2");
    writeHostFile(root + "/tree/.hidden", "h");
    CHECK(fs.removeOnlyDirFiles("/Tree"));
    CHECK(hostExists(root + "/tree"));
    CHECK(!hostExists(root + "/tree/sub"));
    CHECK(!hostExists(root + "/tree/.hidden"));
    CHECK(fs.mkdir(0, "/tree/sub"));
    writeHostFile(root + "/tree/sub/f3", "3");
    // An open file stops the deletion (FR_LOCKED).
    auto [ok, h] = fs.openFile("/tree/sub/f3");
    CHECK(ok);
    CHECK(!fs.removeDirWithFiles("/tree"));
    fs.closeFile(h);
    CHECK(fs.removeDirWithFiles("/tree"));
    CHECK(!hostExists(root + "/tree"));
    CHECK(!fs.removeDirWithFiles("/tree"));
    CHECK(!fs.removeDirWithFiles("/Projects/moved.txt")); // a file is not a directory
    CHECK(!fs.removeDirWithFiles("/"));                   // never the card itself
    CHECK(hostExists(root));
}

void freeList(char** list, int n)
{
    for (int i = 0; i < n; ++i)
    {
        delete[] list[i];
        list[i] = nullptr;
    }
}

void testListings(FileSystemImpl& fs, const std::string& root)
{
    CHECK(fs.mkdir(0, "/List"));
    std::string d = root + "/List";
    writeHostFile(d + "/kick.WAV", "1234");
    writeHostFile(d + "/snare.wav", "12");
    writeHostFile(d + "/inst.pti", "123");
    writeHostFile(d + "/notes.txt", "x");
    writeHostFile(d + "/._kick.wav", "meta");
    writeHostFile(d + "/.DS_Store", "meta");
    writeHostFile(d + "/song.mod", "m");
    writeHostFile(d + "/TrackerPlus_1.2.ptf", "f");
    writeHostFile(d + "/1 Bass.pti", "12345");
    writeHostFile(d + "/12 Lead.PTI", "123");
    writeHostFile(d + "/49 Out.pti", "1");
    writeHostFile(d + "/7x Bad.pti", "1");
    ::mkdir((d + "/Folder").c_str(), 0777);
    ::mkdir((d + "/__MACOSX").c_str(), 0777);
    CHECK(fs.mkdir(1, "/List/Secret")); // hidden attribute
    ::mkdir((d + "/.dotdir").c_str(), 0777);

    char* list[64]{};
    int n = fs.createFilesList("/list", 0, list, 64, 4000, FS::enListFileFilter_wave);
    CHECK_EQ(n, 2);
    if (n == 2)
    {
        CHECK_EQ(std::string(list[0]), std::string("kick.WAV"));
        CHECK_EQ(std::string(list[1]), std::string("snare.wav"));
    }
    n = fs.createFilesList("/list", 0, list, 64, 4000, FS::enListFileFilter_wave_inst);
    CHECK_EQ(n, 7); // 2 wav + inst.pti, 1 Bass, 12 Lead, 49 Out, 7x Bad
    n = fs.createFilesList("/list", 0, list, 64, 4000, FS::enListFileFilter_folder);
    CHECK_EQ(n, 1);
    if (n == 1)
        CHECK_EQ(std::string(list[0]), std::string("/Folder"));
    n = fs.createFilesList("/list", 0, list, 64, 4000, FS::enListFileFilter_firmware);
    CHECK_EQ(n, 1);
    n = fs.createFilesList("/list", 0, list, 64, 4000, FS::enListFileFilter_mod);
    CHECK_EQ(n, 1);
    n = fs.createFilesList("/list", 0, list, 64, 4000, FS::enListFileFilter_all);
    // everything not hidden: 10 files + Folder + __MACOSX
    CHECK_EQ(n, 12);
    n = fs.createFilesList("/list", 3, list, 5, 4000, FS::enListFileFilter_all); // start_line, length
    CHECK_EQ(n, 5);
    n = fs.createFilesList("/list", 0, list, 64, 100, FS::enListFileFilter_all); // too little memory
    CHECK_EQ(n, 0);
    CHECK_EQ(fs.createFilesList("/nolist", 0, list, 64, 4000), FS::kListError);
    freeList(list, 64);

    uint32_t size = 0;
    char* inst[48]{};
    n = fs.createInstrumentsList("/List", inst, 48, &size);
    CHECK_EQ(n, 2);
    CHECK(inst[0] != nullptr && std::string(inst[0]) == "Bass");
    CHECK(inst[11] != nullptr && std::string(inst[11]) == "Lead");
    CHECK_EQ(size, uint32_t(8));
    freeList(inst, 48);
    CHECK_EQ(fs.createInstrumentsList("/nolist", inst, 48, &size), FS::kListError);

    // wav files + visible folders (Folder, __MACOSX)
    CHECK_EQ(fs.countContainedFiles("/List"), 4);
    CHECK_EQ(fs.countContainedFiles("/nolist"), 0);
    // everything, hidden included
    CHECK_EQ(fs.readNbFiles("/List"), 16);

    char names[512];
    char* fileList[32];
    int count = 32;
    fs.listDirContents("/List", FS::kFolders, nullptr, names, sizeof(names), 64, count, fileList);
    count = 32;
    fs.listDirContents("/List", FS::kFolders, nullptr, names, sizeof(names), 64, count, fileList);
    bool hasFolder = false, hasMeta = false, hasSecret = false;
    for (int i = 0; i < count; ++i)
    {
        hasFolder |= std::string(fileList[i]) == "/Folder";
        hasMeta |= std::string(fileList[i]) == "/__MACOSX";
        hasSecret |= std::string(fileList[i]) == "/Secret";
    }
    CHECK(hasFolder);
    CHECK(!hasMeta);
    CHECK(!hasSecret);
    count = 32;
    fs.listDirContents("/List", FS::kFiles, [](const char* n) { return std::strstr(n, ".pti") || std::strstr(n, ".PTI"); },
                       names, sizeof(names), 64, count, fileList);
    CHECK_EQ(count, 5);
    count = 32;
    fs.listDirContents("/List", FS::kFiles, nullptr, names, 12, 64, count, fileList); // tiny buffer
    CHECK(count <= 1);
    count = 32;
    fs.listDirContents("/nolist", FS::kFiles, nullptr, names, sizeof(names), 64, count, fileList);
    CHECK_EQ(count, 0);

    // nesDir_*: every entry with its attributes
    CHECK(fs.nesDir_open("/LIST"));
    char entry[FileSystemImpl::kMaxNameLen + 1];
    uint8_t isDir = 0, isHid = 0;
    uint32_t esize = 0;
    int items = 0, dirs = 0, hidden = 0;
    bool sawSecretHidden = false;
    while (fs.nesDir_readItem(entry, &isDir, &isHid, &esize))
    {
        ++items;
        dirs += isDir;
        hidden += isHid;
        if (std::string(entry) == "Secret")
            sawSecretHidden = isHid != 0;
        if (std::string(entry) == "kick.WAV")
            CHECK_EQ(esize, uint32_t(4));
    }
    CHECK_EQ(items, 16);
    CHECK_EQ(dirs, 4);
    CHECK_EQ(hidden, 4); // ._kick.wav, .DS_Store, .dotdir, Secret
    CHECK(sawSecretHidden);
    fs.nesDir_close();
    CHECK(!fs.nesDir_readItem(entry, &isDir, &isHid, &esize));
    CHECK(!fs.nesDir_open("/nolist"));
}

void testAsyncSectors(FileSystemImpl& fs, const std::string& root)
{
    // 100 KiB of a known pattern: spans 4 virtual clusters of 32 KiB.
    std::string data(100 * 1024, '\0');
    for (size_t i = 0; i < data.size(); ++i)
        data[i] = static_cast<char>((i * 7 + i / 512) & 0xff);
    writeHostFile(root + "/sample.wav", data);

    auto [ok, h] = fs.openFile("/SAMPLE.wav");
    CHECK(ok);
    uint32_t clmt[64]{};
    clmt[0] = 64;
    uint32_t db = 0, csize = 0;
    CHECK(fs.enableFastSeek(h, clmt, 64, &db, &csize));
    CHECK_EQ(csize, FileSystemImpl::kSectorsPerCluster);
    CHECK(db != 0);
    CHECK_EQ(clmt[0], uint32_t(4));
    CHECK_EQ(clmt[1], uint32_t(4)); // clusters
    CHECK(clmt[2] >= 2);
    CHECK_EQ(clmt[3], uint32_t(0));
    CHECK(!fs.enableFastSeek(h, clmt, 3)); // table too small
    CHECK(!fs.enableFastSeek(nullptr, clmt, 64));

    // Same file again (VoiceStreamManager re-opens it): same cluster range.
    auto [ok2, h2] = fs.openFile("/sample.wav");
    uint32_t clmt2[64]{};
    CHECK(ok2 && fs.enableFastSeek(h2, clmt2, 64));
    CHECK_EQ(clmt2[2], clmt[2]);
    fs.closeFile(h2);

    // LBA as VoiceStreamManager::translateOffsetToLba computes it.
    auto lbaOf = [&](uint32_t byteOffset) {
        uint32_t sector = byteOffset / 512;
        return db + (clmt[2] + sector / csize - 2) * csize + sector % csize;
    };
    alignas(4) static uint8_t buf[64 * 512];
    uint32_t offset = 40000; // inside cluster 1
    CHECK(fs.readSectorsAsync(buf, lbaOf(offset), 8));
    bool success = false;
    for (int i = 0; i < 2000 && !fs.pollAsyncRead(&success); ++i)
        sleepMs(1);
    CHECK(success);
    CHECK(!fs.isAsyncReadBusy());
    uint32_t base = (offset / 512) * 512;
    CHECK(std::memcmp(buf, data.data() + base, 8 * 512) == 0);

    // The last sectors run past the end of the file: zero-filled like the rest of a cluster.
    uint32_t lastClusterOffset = 3 * 32768;
    CHECK(fs.readSectorsAsync(buf, lbaOf(lastClusterOffset), 64));
    CHECK(fs.waitAsyncRead());
    size_t tail = data.size() - lastClusterOffset;
    CHECK(std::memcmp(buf, data.data() + lastClusterOffset, tail) == 0);
    bool zeros = true;
    for (size_t i = tail; i < 64 * 512; ++i)
        zeros &= buf[i] == 0;
    CHECK(zeros);

    // Sectors outside any fast-seek file do not exist; bad arguments are refused.
    CHECK(!fs.readSectorsAsync(buf, lbaOf(0) + 4 * 64, 1));
    CHECK(!fs.readSectorsAsync(buf, lbaOf(3 * 32768), 65));
    CHECK(!fs.readSectorsAsync(nullptr, lbaOf(0), 1));
    CHECK(!fs.readSectorsAsync(buf, lbaOf(0), 0));
    // Nothing in flight: poll and wait succeed at once.
    success = false;
    CHECK(fs.pollAsyncRead(&success));
    CHECK(success);
    CHECK(fs.waitAsyncRead());

    // Busy while a read runs: a second one is refused until it is collected.
    CHECK(fs.readSectorsAsync(buf, lbaOf(0), 64));
    bool second = fs.readSectorsAsync(buf, lbaOf(0), 1);
    if (second)
        std::fprintf(stderr, "note: first read finished before the second request\n");
    CHECK(fs.waitAsyncRead());
    CHECK(std::memcmp(buf, data.data(), second ? 512 : 64 * 512) == 0);
    fs.closeFile(h);

    // The table stays usable after the file is closed (VoiceStreamManager keeps it per instrument).
    CHECK(fs.readSectorsAsync(buf, lbaOf(65536), 2));
    CHECK(fs.waitAsyncRead());
    CHECK(std::memcmp(buf, data.data() + 65536, 1024) == 0);
}

void testRemountAndSetRoot(FileSystemImpl& fs, const std::string& root, const std::string& base)
{
    mountEvents.clear();
    fs.setMountEventCallback(onMount);

    auto [ok, h] = fs.openFile("/io.bin");
    CHECK(ok);
    CHECK(fs.remount());
    CHECK(!fs.isFileOpen(h)); // every open file becomes invalid
    char c;
    CHECK_EQ(fs.readFile(&c, 1, h), -1);
    fs.closeFile(h);
    CHECK(mountEvents.empty()); // remount does not report ejection
    CHECK(fs.exists("/io.bin"));

    // A bad new root keeps the old one.
    CHECK(!fs.setRoot(base + "/does-not-exist"));
    CHECK_EQ(fs.root(), root);
    CHECK(fs.isSdCardInserted());
    CHECK(mountEvents.empty());

    // Another card: callbacks false, true; open files closed; content is the new directory's.
    std::string card2 = base + "/card2";
    ::mkdir(card2.c_str(), 0777);
    writeHostFile(card2 + "/other.txt", "2");
    auto [ok2, h2] = fs.openFile("/io.bin");
    CHECK(ok2);
    CHECK(fs.setRoot(card2 + "/"));
    CHECK_EQ(fs.root(), card2);
    CHECK_EQ(mountEvents.size(), size_t(2));
    if (mountEvents.size() == 2)
    {
        CHECK(!mountEvents[0]);
        CHECK(mountEvents[1]);
    }
    CHECK(!fs.isFileOpen(h2));
    fs.closeFile(h2);
    CHECK(fs.exists("/other.txt"));
    CHECK(!fs.exists("/io.bin"));

    // The directory disappears (stick unplugged): ejected, no crash; it comes back: inserted.
    mountEvents.clear();
    std::string moved = base + "/card2-away";
    CHECK(::rename(card2.c_str(), moved.c_str()) == 0);
    sleepMs(600);
    CHECK(!fs.isSdCardInserted());
    CHECK_EQ(mountEvents.size(), size_t(1));
    CHECK(!fs.exists("/other.txt"));
    CHECK(!fs.remount());
    auto [ok3, h3] = fs.openFile("/new.txt", FS::kWriteCreateNew);
    CHECK(!ok3);
    (void)h3;
    CHECK(::rename(moved.c_str(), card2.c_str()) == 0);
    sleepMs(600);
    CHECK(fs.isSdCardInserted());
    CHECK_EQ(mountEvents.size(), size_t(2));
    CHECK(fs.exists("/other.txt"));
    CHECK(fs.setRoot(root));
}
// The stock card content: found next to the program in each install layout, copied without touching the
// user's files, and a second run writes nothing.
void testCardSeed(const std::string& base)
{
    using polypi::seedCard;
    using polypi::stockCardDir;
    // $TMPDIR on macOS ends in a slash: the paths are compared normalised.
    const std::string pkg = std::filesystem::path(base + "/pkg").lexically_normal().string();
    CHECK_EQ(stockCardDir(pkg + "/usr/lib/polypi/"), std::string());
    CHECK_EQ(stockCardDir(""), std::string());
    // The Debian package: /usr/lib/polypi/polypi, /usr/share/polypi/sd-card.
    CHECK(std::system(("mkdir -p '" + pkg + "/usr/lib/polypi' '" + pkg + "/usr/share/polypi/sd-card/System/Themes' '" +
                       pkg + "/usr/bin'").c_str()) == 0);
    const std::string share = pkg + "/usr/share/polypi/sd-card";
    CHECK_EQ(stockCardDir(pkg + "/usr/lib/polypi/"), share);
    CHECK_EQ(stockCardDir(pkg + "/usr/lib/polypi"), share);
    CHECK_EQ(stockCardDir(pkg + "/usr/bin/"), share); // a bin/ next to share/
    // A folder of its own (the macOS app's Resources) wins.
    CHECK(::mkdir((pkg + "/usr/bin/sd-card").c_str(), 0777) == 0);
    CHECK_EQ(stockCardDir(pkg + "/usr/bin/"), pkg + "/usr/bin/sd-card");

    writeHostFile(share + "/System/Themes/a.txt", "theme");
    writeHostFile(share + "/.gitkeep", "");
    const std::string card = base + "/seeded";
    CHECK(::mkdir(card.c_str(), 0777) == 0);
    CHECK(::mkdir((card + "/System").c_str(), 0777) == 0);
    writeHostFile(card + "/mine.txt", "user");
    CHECK_EQ(seedCard(share, card), 1);
    CHECK_EQ(readHostFile(card + "/System/Themes/a.txt"), std::string("theme"));
    CHECK_EQ(readHostFile(card + "/mine.txt"), std::string("user"));
    struct stat st;
    CHECK(::stat((card + "/.gitkeep").c_str(), &st) != 0);
    CHECK_EQ(seedCard(share, card), 0);
    CHECK_EQ(seedCard(base + "/nowhere", card), 0);
}
} // namespace

// Optional argument: the directory to make the test cards in, e.g. a case-sensitive volume, to cover
// the case-insensitive lookup the way it runs on ext4.
int main(int argc, char** argv)
{
    polypi::logSetLevel(polypi::LogLevel::kWarn);
    std::string base = makeTempDir(argc > 1 ? argv[1] : nullptr);
    if (base.empty())
    {
        std::fprintf(stderr, "cannot create a temporary directory\n");
        return 1;
    }
    std::string root = base + "/card";
    ::mkdir(root.c_str(), 0777);

    testRootChecks(base);
    testNoCard(base);
    testCardSeed(base);
    {
        FileSystemImpl fs;
        fs.init(root);
        CHECK(fs.isSdCardInserted());
        testPathsAndCase(fs, root);
        testFileIo(fs);
        testHandles(fs);
        testLocking(fs);
        testRenameRemove(fs, root);
        testListings(fs, root);
        testAsyncSectors(fs, root);
        testRemountAndSetRoot(fs, root, base);
    }
    rmTree(base);
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
