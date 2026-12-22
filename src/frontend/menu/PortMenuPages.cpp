#include "frontend/menu/PortMenuPages.h"

#include "audio/AlsaCards.h"
#include "platform/Log.h"
#include "platform/PlatformImpl.h"
#include "config/PortConfig.h"
#include "frontend/SdlInput.h"
#include "frontend/SdlVideo.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <dirent.h>
#include <strings.h>
#include <sys/stat.h>

namespace polypi
{
namespace
{
const char* kTag = "menu";
const char* kRestart = "after restart";

// Saves one key; on failure says so in the status line.
void save(menu::Menu& m, PortConfig& config, const char* section, const char* key, const std::string& value)
{
    if (config.set(section, key, value))
        PLOG_I(kTag, "[%s] %s = %s saved to %s", section, key, value.c_str(), config.path().c_str());
    else
        m.setStatus("applied, but " + (config.path().empty() ? std::string("polypi.ini") : config.path()) +
                      " could not be written",
                    true);
}

int indexOf(const std::vector<std::string>& v, const std::string& s)
{
    for (size_t i = 0; i < v.size(); ++i)
        if (v[i] == s)
            return static_cast<int>(i);
    return -1;
}

bool isDir(const std::string& path)
{
    struct stat st{};
    return ::stat(path.c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

std::string realPath(const std::string& path)
{
    char buf[PATH_MAX];
    if (::realpath(path.c_str(), buf) != nullptr)
        return buf;
    return path;
}

std::string joinPath(const std::string& dir, const std::string& name)
{
    if (dir.empty() || dir == "/")
        return "/" + name;
    return dir + "/" + name;
}

std::string parentOf(const std::string& dir)
{
    const size_t slash = dir.find_last_of('/');
    if (slash == std::string::npos || slash == 0)
        return "/";
    return dir.substr(0, slash);
}

// "~/x" for paths under the home directory (what polypi.ini gets: readable, survives a user rename).
std::string tildePath(const std::string& path)
{
    const std::string home = homeDir();
    if (!home.empty() && home != "/" && path.compare(0, home.size(), home) == 0 &&
        (path.size() == home.size() || path[home.size()] == '/'))
        return "~" + path.substr(home.size());
    return path;
}

std::vector<std::string> subdirs(const std::string& dir)
{
    std::vector<std::string> out;
    DIR* d = ::opendir(dir.c_str());
    if (d == nullptr)
        return out;
    while (dirent* e = ::readdir(d))
    {
        const std::string name = e->d_name;
        if (name.empty() || name[0] == '.')
            continue;
        if (isDir(joinPath(dir, name)))
            out.push_back(name);
    }
    ::closedir(d);
    std::sort(out.begin(), out.end(),
              [](const std::string& a, const std::string& b) { return ::strcasecmp(a.c_str(), b.c_str()) < 0; });
    return out;
}

// ================================================================ SD card

class SdCardPage : public menu::Page
{
  public:
    explicit SdCardPage(PortMenuContext& c) : Page("SD card"), ctx(c) {}

    void onShow(menu::Menu&) override
    {
        // Browse from the current card (or the nearest folder that exists).
        if (browseDir.empty() || !isDir(browseDir))
        {
            std::string d = ctx.platform.fileSystemImpl().root();
            while (!d.empty() && d != "/" && !isDir(d))
                d = parentOf(d);
            browseDir = d.empty() ? "/" : realPath(d);
            focusUse = true;
        }
    }

    void build(menu::Menu&) override
    {
        FileSystemImpl& fs = ctx.platform.fileSystemImpl();
        heading("SD card folder");
        info("Current card", [&fs] { return fs.root(); })
          .withNote([&fs] { return fs.isSdCardInserted() ? "" : "missing"; });
        info("polypi.ini", [this] {
            const std::string saved = ctx.config.getString("storage", "root");
            return saved.empty() ? std::string("(default ") + tildePath(FileSystemImpl::defaultRoot()) + ")" : saved;
        }).withNote([this] { return ctx.sdFromCommandLine ? "--sd wins at start" : ""; });

        heading("Choose a folder");
        info("Folder", [this] { return browseDir; });
        const int useRow = static_cast<int>(rows().size());
        action("Use this folder as the SD card", [this](menu::Menu& m) { askApply(m, browseDir); })
          .withHelp("Like swapping the card: the tracker re-reads it; the project in memory stays.");
        action("New folder...", [this](menu::Menu& m) { newFolder(m); })
          .withHelp("Creates a folder here and opens it.");
        action("Type a path...", [this](menu::Menu& m) { typePath(m); })
          .withHelp("Absolute, ~/..., or relative to the folder above.");
        action("Read the card again", [this](menu::Menu& m) { reinsert(m); })
          .withHelp("Like taking it out and putting it back: new and changed plugin files are found.");
        if (browseDir != "/")
            action("../", [this](menu::Menu&) { go(parentOf(browseDir), baseName(browseDir)); })
              .withHelp("Parent folder (Backspace).");
        const int first = static_cast<int>(rows().size());
        const std::vector<std::string> dirs = subdirs(browseDir);
        for (const std::string& name : dirs)
            action(name + "/", [this, name](menu::Menu&) { go(joinPath(browseDir, name), {}); })
              .withHelp("Enter opens the folder, Backspace goes up.");
        if (dirs.empty())
            info("(no subfolders)", {});

        if (focusUse)
            cursor = useRow;
        else if (!focusName.empty())
        {
            const int i = indexOf(dirs, focusName);
            cursor = i >= 0 ? first + i : useRow;
        }
        focusUse = false;
        focusName.clear();
    }

    bool handleKey(const menu::Key& k, menu::Menu&) override
    {
        if (k.code == menu::Key::kBackspace && browseDir != "/")
        {
            go(parentOf(browseDir), baseName(browseDir));
            return true;
        }
        return false;
    }

  private:
    static std::string baseName(const std::string& dir)
    {
        const size_t slash = dir.find_last_of('/');
        return slash == std::string::npos ? dir : dir.substr(slash + 1);
    }

    // Opens dir; focus: the subfolder to put the cursor on (coming up from it), else "Use this folder".
    void go(const std::string& dir, const std::string& focus)
    {
        browseDir = realPath(dir);
        focusName = focus;
        focusUse = focus.empty();
        scroll = 0;
        invalidate();
    }

    void askApply(menu::Menu& m, const std::string& dir)
    {
        std::string why;
        if (!FileSystemImpl::isUsableRoot(dir, &why))
        {
            m.setStatus("cannot use " + dir + ": " + why, true);
            return;
        }
        if (dir == ctx.platform.fileSystemImpl().root())
        {
            m.setStatus("this folder already is the SD card");
            return;
        }
        m.confirm("Change the SD card",
                  "Use\n  " + dir +
                    "\nas the SD card? Like swapping the card: the tracker re-reads it; the project in memory stays "
                    "(save it on the new card if you want it there).",
                  [this, &m, dir] { apply(m, dir); }, "Use it", "Cancel");
    }

    void reinsert(menu::Menu& m)
    {
        FileSystemImpl& fs = ctx.platform.fileSystemImpl();
        const bool ok = fs.setRoot(fs.root());
        m.setStatus(ok ? "the card was read again" : "cannot use " + fs.root(), !ok);
    }

    void apply(menu::Menu& m, const std::string& dir)
    {
        FileSystemImpl& fs = ctx.platform.fileSystemImpl();
        if (!fs.setRoot(dir))
        {
            std::string why;
            FileSystemImpl::isUsableRoot(dir, &why);
            m.setStatus("cannot use " + dir + ": " + why, true);
            return;
        }
        save(m, ctx.config, "storage", "root", tildePath(dir));
        if (m.currentPage() == this)
            invalidate();
        m.setStatus("SD card: " + dir + (ctx.sdFromCommandLine ? " (saved; --sd still wins at start)" : " (saved)"));
    }

    void newFolder(menu::Menu& m)
    {
        m.editText("New folder in " + browseDir, "", [this](const std::string& raw, std::string& error) {
            std::string name = raw;
            while (!name.empty() && name.back() == ' ')
                name.pop_back();
            if (name.empty() || name == "." || name == ".." || name.find('/') != std::string::npos)
            {
                error = "a folder name, without '/'";
                return false;
            }
            const std::string path = joinPath(browseDir, name);
            if (::mkdir(path.c_str(), 0755) != 0 && errno != EEXIST)
            {
                error = std::string("cannot create: ") + std::strerror(errno);
                return false;
            }
            PLOG_I(kTag, "folder created: %s", path.c_str());
            go(path, {});
            return true;
        });
    }

    void typePath(menu::Menu& m)
    {
        m.editText("Folder path", browseDir == "/" ? "/" : browseDir + "/",
                   [this, &m](const std::string& raw, std::string& error) {
                       std::string path = expandUser(raw);
                       while (path.size() > 1 && path.back() == '/')
                           path.pop_back();
                       if (path.empty())
                       {
                           error = "empty path";
                           return false;
                       }
                       if (path[0] != '/')
                           path = joinPath(browseDir, path);
                       if (isDir(path))
                       {
                           go(path, {});
                           return true;
                       }
                       struct stat st{};
                       if (::stat(path.c_str(), &st) == 0)
                       {
                           error = "not a folder";
                           return false;
                       }
                       // Missing: offer to create it (with parents).
                       m.confirm("Create folder", path + "\ndoes not exist. Create it?",
                                 [this, &m, path] {
                                     if (makeDirs(path))
                                         go(path, {});
                                     else
                                         m.setStatus("cannot create " + path, true);
                                 },
                                 "Create", "Cancel");
                       return true;
                   });
    }

    PortMenuContext& ctx;
    std::string browseDir;
    std::string focusName;
    bool focusUse = true;
};

// ================================================================ screen

class ScreenPage : public menu::Page
{
  public:
    explicit ScreenPage(PortMenuContext& c) : Page("Screen"), ctx(c) {}

    void build(menu::Menu&) override
    {
        heading("Picture");
        choice(
          "Fit", [] { return std::vector<std::string>{ "letterbox", "integer", "stretch" }; },
          [this] { return static_cast<int>(ctx.video.fitMode()); },
          [this](int i) {
              const FitMode modes[] = { FitMode::kLetterbox, FitMode::kInteger, FitMode::kStretch };
              ctx.video.setFitMode(modes[i]);
              save(*menuOf, ctx.config, "video", "fit", toString(modes[i]));
          })
          .withHelp("letterbox: keep 5:3, largest; integer: whole multiples; stretch: fill (distorted)");
        choice(
          "Filter", [] { return std::vector<std::string>{ "pixelart", "nearest", "linear" }; },
          [this] { return static_cast<int>(ctx.video.scaleFilter()); },
          [this](int i) {
              const ScaleFilter f[] = { ScaleFilter::kPixelArt, ScaleFilter::kNearest, ScaleFilter::kLinear };
              ctx.video.setScaleFilter(f[i]);
              save(*menuOf, ctx.config, "video", "filter", toString(f[i]));
          })
          .withHelp("pixelart: crisp at any scale; nearest: blocky; linear: soft");
        choice(
          "Fullscreen", [] { return std::vector<std::string>{ "auto", "on", "off" }; },
          [this] {
              const int i = indexOf({ "auto", "on", "off" }, ctx.config.getString("video", "fullscreen", "auto"));
              return i < 0 ? 0 : i;
          },
          [this](int i) {
              static const char* v[] = { "auto", "on", "off" };
              save(*menuOf, ctx.config, "video", "fullscreen", v[i]);
          })
          .withNote([this] {
              return ctx.config.getString("video", "fullscreen", "auto") != ctx.fullscreenAtStart ? kRestart : "";
          })
          .withHelp("auto: fullscreen on the console (KMSDRM), a window on a desktop");
        heading("Output");
        info("Size", [this] {
            const FrameLayout& l = ctx.video.layout();
            return std::to_string(l.outputWidth) + "x" + std::to_string(l.outputHeight) + " px, screen " +
                   std::to_string(static_cast<int>(l.frame.w)) + "x" + std::to_string(static_cast<int>(l.frame.h));
        });
    }
    void onShow(menu::Menu& m) override { menuOf = &m; }

  private:
    PortMenuContext& ctx;
    menu::Menu* menuOf = nullptr;
};

// ================================================================ sound

class SoundPage : public menu::Page
{
  public:
    explicit SoundPage(PortMenuContext& c) : Page("Sound"), ctx(c) {}

    void onShow(menu::Menu& m) override
    {
        menuOf = &m;
        // Device lists (SDL's names). The audio subsystem is up when sound runs; otherwise start it
        // just to list (and leave it: cheap, and the menu may be opened again).
        playback.clear();
        recording.clear();
        if (SDL_WasInit(SDL_INIT_AUDIO) == 0)
        {
            if (!ctx.audio.sdlDriver.empty())
                SDL_SetHint(SDL_HINT_AUDIO_DRIVER, ctx.audio.sdlDriver.c_str());
            SDL_InitSubSystem(SDL_INIT_AUDIO);
        }
        const char* drv = SDL_GetCurrentAudioDriver();
        if (drv != nullptr && std::string(drv) == "alsa")
        {
            // Linux: outputs by name (hdmi, jack, usb, card:<id>, AlsaCards.h). SDL's own list opens raw
            // hw: devices (no conversion; the Pi's HDMI refuses them) and repeats each subdevice.
            const auto cards = alsa::listCards();
            playback = alsa::menuChoices(cards, false);
            recording = alsa::menuChoices(cards, true);
            return;
        }
        for (int rec = 0; rec < 2; ++rec)
        {
            int count = 0;
            SDL_AudioDeviceID* ids = rec ? SDL_GetAudioRecordingDevices(&count) : SDL_GetAudioPlaybackDevices(&count);
            for (int i = 0; i < count; ++i)
                if (const char* name = SDL_GetAudioDeviceName(ids[i]))
                {
                    auto& list = rec ? recording : playback;
                    if (indexOf(list, name) < 0)
                        list.push_back(name);
                }
            SDL_free(ids);
        }
    }

    void build(menu::Menu&) override
    {
        heading("Now running");
        info("Sound", [this] {
            const auto& a = ctx.audio;
            std::string s = a.driver;
            if (a.driver == "sdl")
                s += std::string(" (") + (SDL_GetCurrentAudioDriver() ? SDL_GetCurrentAudioDriver() : "?") + "), " +
                     (a.device.empty() ? "default device" : a.device);
            const int frames = a.deviceBuffer > 0 ? a.deviceBuffer : a.buffer;
            char ms[32];
            std::snprintf(ms, sizeof(ms), "%.1f", 1000.0 * frames / 44100.0);
            return s + ", buffer " + std::to_string(frames) + " (" + ms + " ms)";
        });
        heading("Settings (applied after a restart)");
        if (ctx.audio.desktop)
            deviceRow("Output device", ctx.audio.deviceKey.c_str(), playback, ctx.audio.device)
              .withHelp("Desktop session: default = the desktop's sound server (PipeWire, PulseAudio)");
        else
            deviceRow("Output device", ctx.audio.deviceKey.c_str(), playback, ctx.audio.device)
              .withHelp("hdmi, jack (3.5 mm), usb: the Pi's outputs by name; card:<id> a sound card");
        deviceRow("Input device", ctx.audio.inputDeviceKey.c_str(), recording, ctx.audio.inputDevice);
        toggle(
          "Record input", [this] { return ctx.config.getBool("audio", "input", true); },
          [this](bool on) { save(*menuOf, ctx.config, "audio", "input", on ? "on" : "off"); })
          .withNote([this] { return ctx.config.getBool("audio", "input", true) != ctx.audio.input ? kRestart : ""; })
          .withHelp("Capture device for Sample Rec and the line-in monitor");
        choice(
          "Buffer", [this] { return bufferOptions(); },
          [this] { return indexOf(bufferOptions(), std::to_string(savedBuffer())); },
          [this](int i) { save(*menuOf, ctx.config, "audio", "buffer", bufferOptions()[i]); })
          .withNote([this] { return savedBuffer() != ctx.audio.buffer ? kRestart : ""; })
          .withHelp("Frames per device period: smaller = less latency, more dropouts (jack: at least 1152)");
    }

  private:
    int savedBuffer() const { return static_cast<int>(ctx.config.getInt("audio", "buffer", 256)); }

    std::vector<std::string> bufferOptions() const
    {
        std::vector<std::string> o{ "64", "128", "256", "512", "1024", "2048" };
        const std::string cur = std::to_string(savedBuffer());
        if (indexOf(o, cur) < 0)
            o.push_back(cur);
        return o;
    }

    menu::Row& deviceRow(const char* label, const char* key, const std::vector<std::string>& names,
                         const std::string& running)
    {
        auto options = [this, key, &names] {
            std::vector<std::string> o{ "default" };
            o.insert(o.end(), names.begin(), names.end());
            const std::string saved = ctx.config.getString("audio", key, "");
            if (!saved.empty() && saved != "default" && indexOf(o, saved) < 0)
                o.push_back(saved); // an index or part of a name, or a device that is not plugged in
            return o;
        };
        return choice(
          label, options,
          [this, key, options] {
              const std::string saved = ctx.config.getString("audio", key, "");
              return saved.empty() ? 0 : std::max(0, indexOf(options(), saved));
          },
          [this, key, options](int i) {
              save(*menuOf, ctx.config, "audio", key, i == 0 ? "default" : options()[i]);
          })
          .withNote([this, key, running] {
              std::string saved = ctx.config.getString("audio", key, "");
              if (saved == "default")
                  saved.clear();
              std::string run = running == "default" ? "" : running;
              return saved != run ? kRestart : "";
          });
    }

    PortMenuContext& ctx;
    menu::Menu* menuOf = nullptr;
    std::vector<std::string> playback;
    std::vector<std::string> recording;
};

// ================================================================ pads

class PadsPage : public menu::Page
{
  public:
    explicit PadsPage(PortMenuContext& c) : Page("Pads"), ctx(c) {}
    void onShow(menu::Menu& m) override { menuOf = &m; }

    void build(menu::Menu&) override
    {
        heading("Pad grid on the screen");
        choice(
          "Grid", [] { return std::vector<std::string>{ "top", "bottom", "side", "off" }; },
          [this] {
              const PadOverlay order[] = { PadOverlay::kTop, PadOverlay::kBottom, PadOverlay::kSide, PadOverlay::kOff };
              for (int i = 0; i < 4; ++i)
                  if (order[i] == ctx.input.padOverlayOptions().mode)
                      return i;
              return 0;
          },
          [this](int i) {
              const PadOverlay order[] = { PadOverlay::kTop, PadOverlay::kBottom, PadOverlay::kSide, PadOverlay::kOff };
              PadOverlayOptions o = ctx.input.padOverlayOptions();
              o.mode = order[i];
              ctx.input.setPadOverlay(o);
              save(*menuOf, ctx.config, "pads", "overlay", toString(o.mode));
          })
          .withHelp("top/bottom: translucent over the screen; side: in the bars around it; off: only in F1");
        number(
          "Opacity", 5, 100, 5, [this] { return static_cast<int>(ctx.input.padOverlayOptions().opacity * 100.0f + 0.5f); },
          [this](int v) {
              PadOverlayOptions o = ctx.input.padOverlayOptions();
              o.opacity = v / 100.0f;
              ctx.input.setPadOverlay(o);
              save(*menuOf, ctx.config, "pads", "opacity", std::to_string(v) + "%");
          },
          "%")
          .withHelp("Of the unlit pads over the screen (lit and pressed pads are stronger)");
        number(
          "Autohide", 0, 60, 1, [this] { return ctx.input.padOverlayOptions().autohideMs / 1000; },
          [this](int v) {
              PadOverlayOptions o = ctx.input.padOverlayOptions();
              o.autohideMs = v * 1000;
              ctx.input.setPadOverlay(o);
              save(*menuOf, ctx.config, "pads", "autohide", std::to_string(v));
          },
          " s", [](int v) { return v == 0 ? std::string("off") : std::to_string(v) + " s"; })
          .withHelp("Hide the grid after this many seconds without pad keys (0: never)");
        heading("Keys");
        info("Pads layer", [] { return std::string("Caps Lock, or hold right Alt"); });
        info("All keys", [] { return std::string("F1"); });
    }

  private:
    PortMenuContext& ctx;
    menu::Menu* menuOf = nullptr;
};
} // namespace

void addStandardPages(menu::Menu& m, PortMenuContext& ctx)
{
    m.addPage(std::make_unique<SdCardPage>(ctx));
    m.addPage(std::make_unique<ScreenPage>(ctx));
    m.addPage(std::make_unique<SoundPage>(ctx));
    m.addPage(std::make_unique<PadsPage>(ctx));
    m.addPage(makeMidiPage(ctx));
}

} // namespace polypi
