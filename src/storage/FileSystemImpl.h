// FileSystem (core/include/Platform.h) on top of a plain directory: the directory plays the
// tracker's SD card.
//
// The firmware was written against FatFS (platforms/imx/source/FileSystemImpl.cpp, sdmmc/sd/SD.cpp)
// and this class keeps its semantics where the firmware can tell:
//  - paths are relative to the card root ("/Projects/x" and "Projects/x" are the same), '\\' is a
//    separator too, "." and ".." work, an optional drive prefix ("0:") is ignored;
//  - names are case-insensitive even on ext4: an exact match wins, otherwise the first entry that
//    matches ignoring ASCII case is used; new names keep the case they were given;
//  - hidden entries: a leading '.', or the hidden attribute set by mkdir(hidden=1) (UF_HIDDEN on
//    macOS; the FAT attribute on a vfat mount or the "user.polypi.hidden" xattr on Linux);
//  - FatFS file locking (FF_FS_LOCK): a file open for writing cannot be opened again, nor removed
//    or renamed while open; mkdir does not create parents and succeeds if the directory exists;
//  - at most kMaxOpenFiles (= FF_FS_LOCK of the device) handles; handles are stable pointers.
//
// Sector reads for sample streaming (VoiceStreamManager): enableFastSeek() gives every file a
// contiguous range of clusters on a virtual volume (one fragment in the link map table), and
// readSectorsAsync() maps sectors back to (file, offset) and reads them with pread() on a worker
// thread. pollAsyncRead/waitAsyncRead/isAsyncReadBusy behave like the i.MX SD host driver.
//
// The card root can change at run time (setRoot): that is "eject the card, insert another one".
// If the root directory goes away (USB stick unplugged), update() notices it, closes every file and
// reports the card as ejected; when it comes back, the card is mounted again.
//
// Threading: everything except the async read worker runs on the firmware's main thread.
#pragma once

#include "Platform.h"

#include <condition_variable>
#include <functional>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class FileSystemImpl final : public FileSystem
{
  public:
    static constexpr int kMaxOpenFiles = 24;     // FF_FS_LOCK in platforms/imx/config/ffconf.h
    static constexpr int kMaxNameLen = 255;      // FF_MAX_LFN
    static constexpr uint32_t kSectorSize = 512;
    // Geometry of the virtual volume that fast seek / sector reads see.
    static constexpr uint32_t kSectorsPerCluster = 64; // 32 KiB clusters
    static constexpr uint32_t kDatabaseSector = 0x2000;

    FileSystemImpl();
    ~FileSystemImpl();

    // Default card directory: ~/PolyPI (or ~/PolyPI-SD when ~/PolyPI is the PolyPI source tree).
    static std::string defaultRoot();
    // Checks that path can be a card root: an existing, readable and writable directory.
    // On failure, *why (if given) says what is wrong.
    static bool isUsableRoot(const std::string& path, std::string* why = nullptr);

    // Boot: sets the root and mounts it if it is usable, without mount callbacks (the firmware
    // asks isSdCardInserted() itself at start). A root that is not there yet counts as "no card";
    // update() mounts it once it appears.
    void init(const std::string& rootPath);
    // Runtime change of the card directory ("another card inserted"). False, and the old root
    // stays, if the new path is not a usable directory. Closes all files, calls the mount callback
    // with false (if a card was mounted), switches, mounts, calls it with true.
    bool setRoot(const std::string& rootPath);
    const std::string& root() const { return rootDir; }
    // Runs right after every mount (boot, setRoot, re-insertion), before the firmware's mount
    // callback. PlatformImpl uses it to put the native Sample Editor effects on the card.
    void setMountedHook(std::function<void(FileSystemImpl&)> hook) { mountedHook = std::move(hook); }
    // Polls the root directory (rate-limited) for ejection / re-insertion. Main thread.
    void update();

    // ---- FileSystem
    bool isSdCardInserted() override;
    void setMountEventCallback(CardStateChangeCallback funct) override { mountCallback = funct; }
    bool remount() override;

    bool exists(const char* path) override;
    bool rename(const char* oldPath, const char* newPath) override;
    bool mkdir(uint8_t hidden, const char* path, bool pFlag = true) override;
    bool remove(const char* path) override;
    bool removeDirWithFiles(const char* path) override;
    bool removeOnlyDirFiles(const char* path) override;

    size_t getFileSize(const char* path) override;
    size_t getFileSize(FileHandle fileHandle) override;
    size_t getFileAvailable(FileHandle fileHandle) override;

    std::tuple<bool, FileHandle> openFile(const char* filepath,
                                          FileOpenMode openMode = kRead,
                                          FileHandle* fileHandle = nullptr) override;
    int32_t readFile(void* destBuf, size_t bufLen, FileHandle file) override;
    int32_t writeFile(const void* data, size_t dataSize, FileHandle fileHandle) override;
    bool seekFileCur(int offset, FileHandle fileHandle) override;
    bool seekFile(uint32_t pos, FileHandle fileHandle) override;
    void closeFile(FileHandle file, bool deleteOnClose = true) override;
    void endFile(FileHandle file) override;
    bool isFileOpen(FileHandle file) override;
    bool enableFastSeek(FileHandle fileHandle,
                        uint32_t* clmtBuffer,
                        uint32_t clmtElementCount,
                        uint32_t* outDatabaseSector = nullptr,
                        uint32_t* outSectorsPerCluster = nullptr) override;
    bool readSectorsAsync(uint8_t* buffer, uint32_t startSector, uint32_t sectorCount) override;
    bool pollAsyncRead(bool* outSuccess = nullptr) override;
    bool waitAsyncRead() override;
    bool isAsyncReadBusy() override;

    int createInstrumentsList(const char* path, char** list, uint8_t list_length, uint32_t* sizeOut) override;
    int countContainedFiles(const char* path) override;
    int createFilesList(const char* path,
                        uint8_t start_line,
                        char** list,
                        uint8_t list_length,
                        uint16_t max_used_memory,
                        enListFileFilter filter = enListFileFilter_all) override;
    void listDirContents(const char* dirpath,
                         DirContentType contentType,
                         std::function<bool(const char* name)> nameFilter,
                         char* namesBuffer,
                         int namesBufferSize,
                         int maxNameLen,
                         int& outNamesCount,
                         char** fileList) override;

    int readNbFiles(const char* romPath) override;
    bool nesDir_open(const char* path) override;
    bool nesDir_readItem(char* path, uint8_t* isDir, uint8_t* isHid, uint32_t* size) override;
    void nesDir_close() override;

    // ---- for tests / diagnostics
    int openFileCount() const;
    // Host path a card path resolves to (case-insensitively); empty if it does not exist.
    std::string hostPath(const char* cardPath);

    // One directory entry, as FatFS's FILINFO would report it.
    struct DirEntry
    {
        std::string name;
        bool isDir = false;
        bool hidden = false;
        uint64_t size = 0;
    };

  private:
    struct File
    {
        bool used = false;
        int fd = -1;
        bool writable = false;
        uint64_t pos = 0;
        uint64_t dev = 0;
        uint64_t ino = 0;
        std::string path; // host path
    };

    struct Resolved
    {
        std::string path; // host path
        bool exists = false;
        bool isDir = false;
    };

    // Virtual volume region of one file (fast seek).
    struct Region
    {
        uint32_t firstCluster = 0;
        uint32_t clusterCount = 0;
        std::string path;
        int fd = -1; // opened lazily by the worker
    };

    struct DirListing
    {
        bool open = false;
        std::vector<DirEntry> entries;
        size_t next = 0;
        std::string cardPath;
    };

    bool resolve(const char* cardPath, Resolved& out, bool allowMissingLeaf);
    bool readDir(const std::string& hostDir, std::vector<DirEntry>& out);
    bool openListing(const char* cardPath, DirListing& listing);
    bool filterFileEntry(const DirEntry& e, const std::string& dirPath, enListFileFilter filter);
    bool isLocked(uint64_t dev, uint64_t ino, bool forWrite, const File* except) const;
    bool deleteTree(const std::string& hostDir, bool removeDir);

    bool checkRoot();
    void mount();
    void unmount(bool notify);
    void closeAllFiles();

    File* handleFile(FileHandle h);
    File* allocateFile();
    void freeFile(File* f);

    void asyncWorker();

    std::string rootDir;
    bool mounted = false;
    bool rootIsFat = false; // Linux vfat: the hidden attribute is the real FAT one
    uint64_t lastCheckMs = 0;
    CardStateChangeCallback mountCallback = nullptr;
    std::function<void(FileSystemImpl&)> mountedHook;

    File files[kMaxOpenFiles];
    DirListing nesDir;

    // ---- async sector reads
    std::mutex asyncMutex;
    std::condition_variable asyncCv;
    std::thread asyncThread;
    bool asyncQuit = false;
    bool asyncBusy = false;     // a job is queued or running
    bool asyncHasResult = false; // a finished job's result was not collected yet
    bool asyncResult = true;
    uint8_t* jobBuffer = nullptr;
    uint32_t jobSector = 0;
    uint32_t jobCount = 0;
    std::map<std::pair<uint64_t, uint64_t>, Region> regions; // (dev, ino) -> region; asyncMutex
    uint32_t nextCluster = 2;
};
