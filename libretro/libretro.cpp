/*
 * DOSBox-X as a libretro core.
 *
 * DOSBox-X runs as it does on its own, with its in-tree SDL 1.2 built with
 * the dummy video and audio drivers (vs/sdl/include/SDL_config_libretro.h):
 * its main() (dosbox_main here) runs on a libco thread and gives control
 * back to the frontend once per frame's worth of emulated time
 * (increaseticks, src/dosbox.cpp). The frame is the SDL surface DOSBox-X
 * draws into (GFX_EndUpdate, src/gui/sdlmain.cpp), the sound what its mixer
 * has ready (MIXER_LibretroPull, src/hardware/mixer.cpp), and the keyboard
 * and mouse reach it as SDL events, as they would from a window.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

#include "libretro.h"
#include "libco.h"
#include "SDL.h"

#include "libretro_dosbox_x.h"
#include "libretro_vfs.h"
#include "libs/physfs/physfs.h"

/* src/hardware/joystick.cpp (Bitu as libretro/config.h has it) */
void JOYSTICK_Enable(uintptr_t which, bool enabled);
void JOYSTICK_Button(uintptr_t which, uintptr_t num, bool pressed);
void JOYSTICK_Move_X(uintptr_t which, float x);
void JOYSTICK_Move_Y(uintptr_t which, float y);
/* src/ints/int10_memory.cpp: the 8x8 font, for the on-screen keyboard */
extern uint8_t int10_font_08[256 * 8];

int dosbox_main(int argc, char *argv[]);
void MIXER_LibretroPull(int16_t *out, unsigned frames);
unsigned MIXER_LibretroRate(void);

static retro_environment_t environ_cb;
static retro_video_refresh_t video_cb;
static retro_audio_sample_batch_t audio_batch_cb;
static retro_input_poll_t input_poll_cb;
static retro_input_state_t input_state_cb;
static retro_log_printf_t log_cb;

static cothread_t main_thread;
static cothread_t emu_thread;
static bool emu_done;
/* Frames the machine has run (a state needs it started) */
static unsigned long frames_run;

static std::string content_path;
static std::string system_dir;
static std::string save_dir;

const char *LIBRETRO_SystemDir(void)
{
    return system_dir.c_str();
}

/* The frontend's MIDI output (the "retroarch" MIDI device) */
static retro_midi_interface midi_interface;
static bool have_midi_interface;

retro_midi_interface *LIBRETRO_MidiInterface(void)
{
    return have_midi_interface ? &midi_interface : nullptr;
}

/* Frames a second: 60, or the emulated monitor's refresh rate (frame rate
 * option) */
static double core_fps = 60.0;
static bool emulated_fps;
double LIBRETRO_RefreshRate(void);
#define CORE_RATE 48000

static double frame_ms_frac;

/* the last frame DOSBox-X drew, XRGB8888 */
static std::vector<uint32_t> frame;
static unsigned frame_w = 640, frame_h = 400;
static bool frame_new;

static void log_printf(enum retro_log_level level, const char *fmt, ...)
{
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (log_cb)
        log_cb(level, "%s", buf);
    else
        fputs(buf, stderr);
}

/* ---- called from DOSBox-X, on the emulation thread ---- */

void libretro_yield(void)
{
    co_switch(main_thread);
}

unsigned libretro_frame_ms(void)
{
    frame_ms_frac += 1000.0 / core_fps;
    unsigned ms = (unsigned)frame_ms_frac;
    frame_ms_frac -= ms;
    return ms;
}

void libretro_present(SDL_Surface *surface)
{
    if (!surface || !surface->pixels || surface->w <= 0 || surface->h <= 0)
        return;
    const unsigned w = (unsigned)surface->w, h = (unsigned)surface->h;
    frame.resize((size_t)w * h);
    const SDL_PixelFormat *fmt = surface->format;
    const uint8_t *src = (const uint8_t *)surface->pixels;
    if (fmt->BytesPerPixel == 4) {
        for (unsigned y = 0; y < h; y++)
            memcpy(&frame[(size_t)y * w], src + (size_t)y * surface->pitch, (size_t)w * 4);
    } else {
        for (unsigned y = 0; y < h; y++) {
            const uint8_t *row = src + (size_t)y * surface->pitch;
            for (unsigned x = 0; x < w; x++) {
                Uint32 px = 0;
                switch (fmt->BytesPerPixel) {
                case 1: px = row[x]; break;
                case 2: px = ((const Uint16 *)row)[x]; break;
                case 3: px = row[x * 3] | (row[x * 3 + 1] << 8) | (row[x * 3 + 2] << 16); break;
                }
                Uint8 r, g, b;
                SDL_GetRGB(px, (SDL_PixelFormat *)fmt, &r, &g, &b);
                frame[(size_t)y * w + x] = ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
            }
        }
    }
    frame_w = w;
    frame_h = h;
    frame_new = true;
}

extern "C" int libretro_putenv(const char *s)
{
    const char *eq = strchr(s, '=');
#ifdef _WIN32
    /* "NAME=" removes it there */
    if (!eq)
        return _putenv((std::string(s) + "=").c_str());
    return _putenv(s);
#else
    if (!eq)
        return unsetenv(s);
    return setenv(std::string(s, (size_t)(eq - s)).c_str(), eq + 1, 1);
#endif
}

static bool reset_requested;

bool libretro_reset_requested(void)
{
    const bool r = reset_requested;
    reset_requested = false;
    return r;
}

void libretro_log_msg(const char *msg)
{
    log_printf(RETRO_LOG_INFO, "[dosbox-x] %s\n", msg);
}

[[noreturn]] void libretro_emu_exit(const char *why)
{
    log_printf(RETRO_LOG_ERROR, "[dosbox-x] %s", why);
    emu_done = true;
    for (;;)
        co_switch(main_thread);
}

/* ---- core options: DOSBox-X settings, set when the content starts ---- */

struct CoreOption {
    const char *key;
    const char *setting; /* "section key" for -set */
    const char *desc;    /* "Label; default|value|..." */
};

static const CoreOption core_options[] = {
    { "dosbox_x_machine", "dosbox machine",
      "Machine (restart); svga_s3|vgaonly|svga_et4000|svga_paradise|ega|cga|tandy|pcjr|hercules|pc98" },
    { "dosbox_x_memsize", "dosbox memsize", "Memory in MB (restart); 16|1|2|4|8|32|64|128|256|512" },
    { "dosbox_x_core", "cpu core", "CPU core (restart); auto|dynamic|normal|simple" },
    { "dosbox_x_cputype", "cpu cputype",
      "CPU type (restart); auto|386|486|pentium|pentium_mmx|ppro_slow|pentium_ii|286|8086" },
    { "dosbox_x_cycles", "cpu cycles", "CPU cycles (restart); max|auto|3000|8000|20000|50000|100000|200000" },
    { "dosbox_x_sbtype", "sblaster sbtype", "Sound Blaster (restart); sb16|sbpro2|sb2|sb1|gb|ess1688|none" },
    { "dosbox_x_gus", "gus gus", "Gravis Ultrasound (restart); false|true" },
    { "dosbox_x_xms", "dos xms", "XMS memory (restart); true|false" },
    { "dosbox_x_ems", "dos ems", "EMS memory (restart); true|false" },
    { "dosbox_x_umb", "dos umb", "Upper memory blocks (restart); true|false" },
    { "dosbox_x_keyboardlayout", "dos keyboardlayout",
      "DOS keyboard layout (restart); us|uk|fr|gr|it|sp|be|sf|sg|nl|dk|no|sv|su|po|br|pl|cz|hu|ru|auto" },
    { "dosbox_x_mididevice", "midi mididevice",
      "MIDI (restart); default|soundfont|mt32|retroarch|none" },
};

/* The core's own options (not DOSBox-X settings) */
static const retro_variable pad_options[] = {
    { "dosbox_x_joystick", "Gamepad as joystick (left stick, A and B); enabled|disabled" },
    { "dosbox_x_framerate", "Frame rate (60, or the emulated monitor's, such as 70 Hz VGA, for VRR displays); 60|emulated" },
};

static bool option_on(const char *key, bool def)
{
    retro_variable var = { key, nullptr };
    if (!environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) || !var.value)
        return def;
    return strcmp(var.value, "enabled") == 0;
}

static bool frame_rate_option(void)
{
    retro_variable var = { "dosbox_x_framerate", nullptr };
    return environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) && var.value && !strcmp(var.value, "emulated");
}

static void set_core_options(retro_environment_t cb)
{
    std::vector<retro_variable> vars;
    for (const auto &o : core_options)
        vars.push_back({ o.key, o.desc });
    for (const auto &o : pad_options)
        vars.push_back(o);
    vars.push_back({ nullptr, nullptr });
    cb(RETRO_ENVIRONMENT_SET_VARIABLES, vars.data());
}

static void core_option_args(std::vector<std::string> &args)
{
    for (const auto &o : core_options) {
        retro_variable var = { o.key, nullptr };
        if (!environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE, &var) || !var.value)
            continue;
        args.push_back("-set");
        args.push_back(std::string(o.setting) + "=" + var.value);
    }
}

/* ---- ZIP content ---- */

/* The file names in a ZIP's central directory */
static std::vector<std::string> zip_names(const std::string &path)
{
    std::vector<std::string> names;
    FILE *f = lrvfs_fopen_any(path.c_str(), "rb");
    if (!f)
        return names;
    fseek(f, 0, SEEK_END);
    const long size = ftell(f);
    /* the end of central directory record: within the last 64 KB + 22 */
    const long tail = size < 65557 ? size : 65557;
    std::vector<unsigned char> buf((size_t)tail);
    fseek(f, size - tail, SEEK_SET);
    if (fread(buf.data(), 1, buf.size(), f) != buf.size()) {
        fclose(f);
        return names;
    }
    auto u16 = [](const unsigned char *p) { return (unsigned)p[0] | ((unsigned)p[1] << 8); };
    auto u32 = [](const unsigned char *p) {
        return (unsigned long)p[0] | ((unsigned long)p[1] << 8) | ((unsigned long)p[2] << 16) | ((unsigned long)p[3] << 24);
    };
    long eocd = -1;
    for (long i = tail - 22; i >= 0; i--)
        if (buf[i] == 'P' && buf[i + 1] == 'K' && buf[i + 2] == 5 && buf[i + 3] == 6) {
            eocd = i;
            break;
        }
    if (eocd < 0) {
        fclose(f);
        return names;
    }
    const unsigned count = u16(&buf[eocd + 10]);
    const unsigned long cd_size = u32(&buf[eocd + 12]), cd_offset = u32(&buf[eocd + 16]);
    std::vector<unsigned char> cd(cd_size);
    fseek(f, (long)cd_offset, SEEK_SET);
    if (fread(cd.data(), 1, cd.size(), f) == cd.size()) {
        size_t at = 0;
        for (unsigned n = 0; n < count && at + 46 <= cd.size(); n++) {
            const unsigned name_len = u16(&cd[at + 28]), extra = u16(&cd[at + 30]), comment = u16(&cd[at + 32]);
            if (at + 46 + name_len > cd.size())
                break;
            names.emplace_back((const char *)&cd[at + 46], name_len);
            at += 46 + name_len + extra + comment;
        }
    }
    fclose(f);
    return names;
}

static std::string lower(std::string s)
{
    for (auto &c : s)
        c = (char)tolower((unsigned char)c);
    return s;
}

/* The files of a 7z, two levels deep, read with the physfs that mounts it */
static std::vector<std::string> sevenzip_names(const std::string &path)
{
    std::vector<std::string> names;
    if (PHYSFS_isInit() || !PHYSFS_init("/"))
        return names;
    if (PHYSFS_mount(path.c_str(), NULL, 0)) {
        char **top = PHYSFS_enumerateFiles("");
        for (char **t = top; t && *t; t++) {
            if (PHYSFS_isDirectory(*t)) {
                char **sub = PHYSFS_enumerateFiles(*t);
                for (char **s = sub; s && *s; s++)
                    names.push_back(std::string(*t) + "/" + *s);
                PHYSFS_freeList(sub);
            } else
                names.push_back(*t);
        }
        PHYSFS_freeList(top);
        PHYSFS_unmount(path.c_str());
    }
    PHYSFS_deinit();
    return names;
}

/* The program an archive of a game runs: its folder (when everything is in
 * one) and the one .exe/.com/.bat there that is not a setup program or a
 * readme, the one named as the folder or the archive if there are more;
 * empty when unsure */
static void archive_program(const std::string &path, bool zip, std::string &folder, std::string &program)
{
    const std::vector<std::string> names = zip ? zip_names(path) : sevenzip_names(path);
    folder.clear();
    program.clear();
    if (names.empty())
        return;
    std::string top;
    bool one_top = true;
    for (const auto &n : names) {
        const size_t slash = n.find('/');
        const std::string t = slash == std::string::npos ? std::string() : n.substr(0, slash);
        if (t.empty() || (!top.empty() && t != top)) {
            one_top = false;
            break;
        }
        top = t;
    }
    if (one_top)
        folder = top;
    std::string base = path.substr(path.find_last_of("/\\") + 1);
    base = lower(base.substr(0, base.find_first_of(" .(")));
    std::vector<std::string> found;
    for (const auto &n : names) {
        std::string rel = one_top ? n.substr(top.size() + 1) : n;
        if (rel.empty() || rel.find('/') != std::string::npos || rel.size() < 5)
            continue;
        const std::string l = lower(rel), ext = l.substr(l.size() - 4);
        if (ext != ".exe" && ext != ".com" && ext != ".bat")
            continue;
        if (l.find("setup") != std::string::npos || l.find("install") != std::string::npos ||
            l.find("config") != std::string::npos || l.find("setsound") != std::string::npos ||
            l.find("readme") != std::string::npos)
            continue;
        found.push_back(rel);
    }
    if (found.size() == 1) {
        program = found[0];
        return;
    }
    const std::string want = lower(one_top ? top.substr(0, top.find_first_of(" .(")) : base);
    for (const auto &rel : found) {
        const std::string l = lower(rel);
        if (l.substr(0, l.size() - 4) == want || l.substr(0, l.size() - 4) == base) {
            program = rel;
            return;
        }
    }
}

/* ---- disk control: the content's CDs (D:) or floppies (A:) ---- */

int LIBRETRO_DiskCount(int drive);
int LIBRETRO_DiskIndex(int drive);
void LIBRETRO_DiskSet(int drive, unsigned int index);

static int disk_drive = -1; /* 3 = D:, 0 = A: */
static std::vector<std::string> disk_paths;
static bool disk_ejected;

static unsigned disk_count(void)
{
    const int mounted = disk_drive < 0 ? 0 : LIBRETRO_DiskCount(disk_drive);
    return mounted > 0 ? (unsigned)mounted : (unsigned)disk_paths.size();
}

static bool RETRO_CALLCONV disk_set_eject_state(bool ejected)
{
    disk_ejected = ejected;
    return true;
}
static bool RETRO_CALLCONV disk_get_eject_state(void) { return disk_ejected; }
static unsigned RETRO_CALLCONV disk_get_image_index(void)
{
    return disk_drive >= 0 && LIBRETRO_DiskCount(disk_drive) > 0 ? (unsigned)LIBRETRO_DiskIndex(disk_drive) : 0;
}
static bool RETRO_CALLCONV disk_set_image_index(unsigned index)
{
    if (index >= disk_count())
        return index == disk_count(); /* no disk: left as it is */
    /* before the machine has mounted them, nothing to change */
    if (disk_drive >= 0 && LIBRETRO_DiskCount(disk_drive) > 1)
        LIBRETRO_DiskSet(disk_drive, index);
    return true;
}
static unsigned RETRO_CALLCONV disk_get_num_images(void) { return disk_count(); }
static bool RETRO_CALLCONV disk_replace_image_index(unsigned, const struct retro_game_info *) { return false; }
static bool RETRO_CALLCONV disk_add_image_index(void) { return false; }
static bool RETRO_CALLCONV disk_set_initial_image(unsigned, const char *) { return false; }
static bool RETRO_CALLCONV disk_get_image_path(unsigned index, char *path, size_t len)
{
    if (index >= disk_paths.size() || !path || !len)
        return false;
    snprintf(path, len, "%s", disk_paths[index].c_str());
    return true;
}
static bool RETRO_CALLCONV disk_get_image_label(unsigned index, char *label, size_t len)
{
    if (index >= disk_paths.size() || !label || !len)
        return false;
    const std::string &p = disk_paths[index];
    const size_t slash = p.find_last_of("/\\");
    snprintf(label, len, "%s", slash == std::string::npos ? p.c_str() : p.c_str() + slash + 1);
    return true;
}

static void set_disk_control(void)
{
    static retro_disk_control_ext_callback cb = {
        disk_set_eject_state, disk_get_eject_state, disk_get_image_index, disk_set_image_index,
        disk_get_num_images, disk_replace_image_index, disk_add_image_index, disk_set_initial_image,
        disk_get_image_path, disk_get_image_label,
    };
    environ_cb(RETRO_ENVIRONMENT_SET_DISK_CONTROL_EXT_INTERFACE, &cb);
}

/* The images an .m3u lists, relative to its folder */
static std::vector<std::string> m3u_images(const std::string &m3u)
{
    std::vector<std::string> out;
    FILE *f = lrvfs_fopen_any(m3u.c_str(), "rb");
    if (!f)
        return out;
    const size_t slash = m3u.find_last_of("/\\");
    const std::string folder = slash == std::string::npos ? std::string() : m3u.substr(0, slash + 1);
    char line[4096];
    while (fgets(line, sizeof(line), f)) {
        std::string l(line);
        while (!l.empty() && (l.back() == '\n' || l.back() == '\r' || l.back() == ' ' || l.back() == '\t'))
            l.pop_back();
        size_t start = 0;
        while (start < l.size() && (l[start] == ' ' || l[start] == '\t'))
            start++;
        l = l.substr(start);
        if (l.size() >= 3 && (unsigned char)l[0] == 0xEF && (unsigned char)l[1] == 0xBB && (unsigned char)l[2] == 0xBF)
            l = l.substr(3);
        if (l.empty() || l[0] == '#')
            continue;
        const bool absolute = l[0] == '/' || l[0] == '\\' || (l.size() > 1 && l[1] == ':') || lrvfs_is(l.c_str());
        out.push_back(absolute ? l : folder + l);
    }
    fclose(f);
    return out;
}

static bool is_cd_image(const std::string &path)
{
    const size_t dot = path.find_last_of('.');
    const std::string ext = dot == std::string::npos ? std::string() : lower(path.substr(dot));
    return ext == ".cue" || ext == ".iso" || ext == ".chd" || ext == ".bin" || ext == ".mds" || ext == ".ccd";
}

static bool regular_file(const std::string &path)
{
    struct stat st;
    return !path.empty() && lrvfs_stat_any(path.c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

/* The content's own configuration: GAME.conf beside GAME.EXE (GAME.ZIP...),
 * else dosbox.conf in its folder; empty with none */
static std::string game_conf(const std::string &content)
{
    const size_t slash = content.find_last_of("/\\");
    const size_t dot = content.find_last_of('.');
    if (dot != std::string::npos && (slash == std::string::npos || dot > slash)) {
        const std::string beside = content.substr(0, dot) + ".conf";
        if (regular_file(beside))
            return beside;
    }
    const std::string folder = slash == std::string::npos ? std::string() : content.substr(0, slash + 1);
    for (const char *name : { "dosbox.conf", "dosbox-x.conf" })
        if (regular_file(folder + name))
            return folder + name;
    return std::string();
}

/* The folder of a local file (not one of the frontend's VFS), to run in */
static std::string local_folder(const std::string &path)
{
    if (lrvfs_is(path.c_str()))
        return std::string();
    const size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
}

static void emu_entry(void)
{
    std::vector<std::string> args;
    args.push_back("dosbox-x");
    args.push_back("-fastlaunch");
    args.push_back("-nomenu");
    /* its own settings, not a dosbox-x.conf of the user's (nor one written) */
    args.push_back("-defaultconf");
    args.push_back("-nopromptfolder");
    args.push_back("-set");
    args.push_back("sdl output=surface");
    args.push_back("-set");
    args.push_back("sdl usescancodes=false");
    args.push_back("-set");
    args.push_back("mixer rate=48000");
    /* closing the content quits without asking */
    args.push_back("-set");
    args.push_back("dosbox quit warning=false");
    /* DOS=HIGH turns A20 on, which crashes older programs that wrap around
     * 1 MB (DOSBox did not load DOS high); low costs no conventional memory */
    args.push_back("-set");
    args.push_back("config dos=low, umb");
    const size_t dot = content_path.find_last_of("./\\");
    const std::string ext = dot != std::string::npos && content_path[dot] == '.' ? lower(content_path.substr(dot)) : "";
    const bool is_conf = content_path.size() > 5 && lower(content_path.substr(content_path.size() - 5)) == ".conf";
    /* Configurations: system/dosbox-x.conf for every game, then the game's
     * own (GAME.conf, dosbox.conf beside the content). A configuration as
     * content, or a game's own, sets the machine itself: the core's options
     * would override it (-set wins over -conf; an installed Windows sees
     * other hardware) */
    if (!system_dir.empty() && regular_file(system_dir + "/dosbox-x.conf")) {
        args.push_back("-conf");
        args.push_back(system_dir + "/dosbox-x.conf");
    }
    const std::string own_conf = is_conf ? std::string() : game_conf(content_path);
    if (!own_conf.empty()) {
        log_printf(RETRO_LOG_INFO, "[dosbox-x] the game's configuration: %s\n", own_conf.c_str());
        args.push_back("-conf");
        args.push_back(own_conf);
    }
    if (!is_conf && own_conf.empty())
        core_option_args(args);
    if (ext == ".zip" || ext == ".7z") {
        /* mounted as C: (physfs), the game's program run if it is clear
         * which one; else at the prompt in its folder */
        std::string folder, program;
        archive_program(content_path, ext == ".zip", folder, program);
        args.push_back("-c");
        args.push_back("MOUNT C \"" + content_path + "\"");
        args.push_back("-c");
        args.push_back("C:");
        if (!folder.empty()) {
            args.push_back("-c");
            args.push_back("CD \"" + folder + "\"");
        }
        if (!program.empty()) {
            args.push_back("-c");
            args.push_back(program);
        }
        log_printf(RETRO_LOG_INFO, "[dosbox-x] %s: folder \"%s\", program \"%s\"\n", content_path.c_str(),
                   folder.c_str(), program.c_str());
    } else if (ext == ".iso" || ext == ".cue" || ext == ".chd") {
        /* a CD in D:, the prompt there (its own command line would mount
         * the image's folder as C:, no folder of the frontend's VFS) */
        args.push_back("-c");
        args.push_back("IMGMOUNT D \"" + content_path + "\" -t iso");
        args.push_back("-c");
        args.push_back("D:");
        disk_drive = 3;
        disk_paths.assign(1, content_path);
    } else if (ext == ".m3u" && !disk_paths.empty()) {
        /* the discs of a game, swapped from the frontend's disk control:
         * CDs in D:, floppies in A: */
        const bool cd = is_cd_image(disk_paths[0]);
        std::string mount = cd ? "IMGMOUNT D" : "IMGMOUNT A";
        for (const auto &p : disk_paths)
            mount += " \"" + p + "\"";
        mount += cd ? " -t iso" : " -t floppy";
        args.push_back("-c");
        args.push_back(mount);
        args.push_back("-c");
        args.push_back(cd ? "D:" : "A:");
        disk_drive = cd ? 3 : 0;
    } else if (is_conf) {
        /* a configuration whose [autoexec] mounts and starts everything
         * (eXoWin9x's Play.conf: IMGMOUNT of the disks, BOOT -l c) */
        args.push_back("-conf");
        args.push_back(content_path);
    } else if (!content_path.empty()) {
        args.push_back(content_path);
    }

    std::vector<char *> argv;
    for (auto &a : args)
        argv.push_back(&a[0]);
    argv.push_back(nullptr);

    /* A configuration's relative paths (MOUNT C GAME, IMGMOUNT D CD/GAME.CUE)
     * are from its folder, as when DOSBox runs from there */
    char cwd[4096];
    const bool had_cwd = getcwd(cwd, sizeof(cwd)) != nullptr;
    const std::string run_in = is_conf ? local_folder(content_path)
                                       : (own_conf.empty() ? std::string() : local_folder(own_conf));
    if (!run_in.empty() && chdir(run_in.c_str()) != 0)
        log_printf(RETRO_LOG_WARN, "[dosbox-x] cannot run in %s\n", run_in.c_str());

    dosbox_main((int)args.size(), argv.data());

    if (!run_in.empty() && had_cwd && chdir(cwd) != 0)
        log_printf(RETRO_LOG_WARN, "[dosbox-x] cannot go back to %s\n", cwd);

    emu_done = true;
    log_printf(RETRO_LOG_INFO, "[dosbox-x] emulation ended\n");
    for (;;)
        co_switch(main_thread);
}

/* ---- input ---- */

static bool key_down[RETROK_LAST];

static void push_key(unsigned code, bool down)
{
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = down ? SDL_KEYDOWN : SDL_KEYUP;
    ev.key.state = down ? SDL_PRESSED : SDL_RELEASED;
    /* libretro's key codes are SDL 1.2's */
    ev.key.keysym.sym = (SDLKey)code;
    SDL_PushEvent(&ev);
}

/* The frontend's key events (not every key polled each frame); the
 * frontend's own key repeats are left out, DOS repeats keys itself */
static void RETRO_CALLCONV keyboard_event(bool down, unsigned keycode, uint32_t character, uint16_t key_modifiers)
{
    (void)character;
    (void)key_modifiers;
    if (keycode == 0 || keycode >= RETROK_LAST || key_down[keycode] == down)
        return;
    key_down[keycode] = down;
    push_key(keycode, down);
}

static bool mouse_buttons[3];

static void mouse_motion(int dx, int dy)
{
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = SDL_MOUSEMOTION;
    ev.motion.xrel = (Sint16)dx;
    ev.motion.yrel = (Sint16)dy;
    SDL_PushEvent(&ev);
}

static void mouse_button(Uint8 button, bool down)
{
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
    ev.button.button = button;
    ev.button.state = down ? SDL_PRESSED : SDL_RELEASED;
    SDL_PushEvent(&ev);
}

/* A touchscreen as a touchpad: a finger dragged moves the mouse as far as
 * it moves on the picture, a short tap clicks the left button. Not while a
 * mouse moves or holds a button (a frontend's pointer follows its mouse) */
static void poll_touch(bool mouse_used)
{
    static bool touching, moved, click_up;
    static int last_x, last_y, frames, rest_x, rest_y;
    if (click_up) {
        mouse_button(SDL_BUTTON_LEFT, false);
        click_up = false;
    }
    const bool down = !mouse_used && input_state_cb(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_PRESSED) != 0;
    if (!down) {
        if (touching && !moved && frames < 15) {
            mouse_button(SDL_BUTTON_LEFT, true);
            click_up = true;
        }
        touching = false;
        return;
    }
    const int x = input_state_cb(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_X);
    const int y = input_state_cb(0, RETRO_DEVICE_POINTER, 0, RETRO_DEVICE_ID_POINTER_Y);
    if (!touching) {
        touching = true;
        moved = false;
        frames = 0;
        rest_x = rest_y = 0;
    } else {
        /* -0x7FFF..0x7FFF across the picture, in its pixels */
        const int fx = (x - last_x) * (int)frame_w + rest_x;
        const int fy = (y - last_y) * (int)frame_h + rest_y;
        const int dx = fx / 65534, dy = fy / 65534;
        rest_x = fx % 65534;
        rest_y = fy % 65534;
        if (dx || dy) {
            mouse_motion(dx, dy);
            if (abs(dx) + abs(dy) > 1)
                moved = true;
        }
        frames++;
    }
    last_x = x;
    last_y = y;
}

static void poll_mouse(void)
{
    const int dx = input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_X);
    const int dy = input_state_cb(0, RETRO_DEVICE_MOUSE, 0, RETRO_DEVICE_ID_MOUSE_Y);
    if (dx || dy)
        mouse_motion(dx, dy);
    bool any_button = false;
    static const unsigned ids[3] = { RETRO_DEVICE_ID_MOUSE_LEFT, RETRO_DEVICE_ID_MOUSE_MIDDLE,
                                     RETRO_DEVICE_ID_MOUSE_RIGHT };
    static const Uint8 sdl_buttons[3] = { SDL_BUTTON_LEFT, SDL_BUTTON_MIDDLE, SDL_BUTTON_RIGHT };
    for (int i = 0; i < 3; i++) {
        const bool down = input_state_cb(0, RETRO_DEVICE_MOUSE, 0, ids[i]) != 0;
        any_button = any_button || down;
        if (down != mouse_buttons[i]) {
            mouse_buttons[i] = down;
            mouse_button(sdl_buttons[i], down);
        }
    }
    poll_touch(dx || dy || any_button);
}


/* ---- gamepad ----
 *
 * Port 1's gamepad: the left stick and A/B are the PC joystick (when on),
 * the D-pad the arrow keys, Start Enter, Select Esc, X Space, Y Left Ctrl,
 * L1 Left Alt, R1 Left Shift, the right stick the mouse with L2/R2 its
 * buttons, and L3 the on-screen keyboard. Without the joystick, A is the
 * keypad's Enter and B Backspace. */

static bool pad_key_down[RETROK_LAST];
static bool joystick_on = true;

/* a key held by the gamepad or the on-screen keyboard; a key the
 * keyboard holds is left to the keyboard */
static void pad_key(unsigned code, bool down)
{
    if (pad_key_down[code] == down)
        return;
    pad_key_down[code] = down;
    if (key_down[code])
        return;
    push_key(code, down);
}

static void push_mouse_button(Uint8 button, bool down)
{
    SDL_Event ev;
    memset(&ev, 0, sizeof(ev));
    ev.type = down ? SDL_MOUSEBUTTONDOWN : SDL_MOUSEBUTTONUP;
    ev.button.button = button;
    ev.button.state = down ? SDL_PRESSED : SDL_RELEASED;
    SDL_PushEvent(&ev);
}

/* ---- on-screen keyboard ---- */

struct OskKey {
    const char *label;
    unsigned code;
    unsigned w; /* in half key widths, 30 to a row */
};

static const OskKey osk_row0[] = {
    { "Esc", RETROK_ESCAPE, 2 }, { "F1", RETROK_F1, 2 }, { "F2", RETROK_F2, 2 }, { "F3", RETROK_F3, 2 },
    { "F4", RETROK_F4, 2 }, { "F5", RETROK_F5, 2 }, { "F6", RETROK_F6, 2 }, { "F7", RETROK_F7, 2 },
    { "F8", RETROK_F8, 2 }, { "F9", RETROK_F9, 2 }, { "F10", RETROK_F10, 2 }, { "F11", RETROK_F11, 2 },
    { "F12", RETROK_F12, 2 }, { "Del", RETROK_DELETE, 4 },
};
static const OskKey osk_row1[] = {
    { "`", RETROK_BACKQUOTE, 2 }, { "1", RETROK_1, 2 }, { "2", RETROK_2, 2 }, { "3", RETROK_3, 2 },
    { "4", RETROK_4, 2 }, { "5", RETROK_5, 2 }, { "6", RETROK_6, 2 }, { "7", RETROK_7, 2 },
    { "8", RETROK_8, 2 }, { "9", RETROK_9, 2 }, { "0", RETROK_0, 2 }, { "-", RETROK_MINUS, 2 },
    { "=", RETROK_EQUALS, 2 }, { "Bksp", RETROK_BACKSPACE, 4 },
};
static const OskKey osk_row2[] = {
    { "Tab", RETROK_TAB, 3 }, { "Q", RETROK_q, 2 }, { "W", RETROK_w, 2 }, { "E", RETROK_e, 2 },
    { "R", RETROK_r, 2 }, { "T", RETROK_t, 2 }, { "Y", RETROK_y, 2 }, { "U", RETROK_u, 2 },
    { "I", RETROK_i, 2 }, { "O", RETROK_o, 2 }, { "P", RETROK_p, 2 }, { "[", RETROK_LEFTBRACKET, 2 },
    { "]", RETROK_RIGHTBRACKET, 2 }, { "\\", RETROK_BACKSLASH, 3 },
};
static const OskKey osk_row3[] = {
    { "Caps", RETROK_CAPSLOCK, 4 }, { "A", RETROK_a, 2 }, { "S", RETROK_s, 2 }, { "D", RETROK_d, 2 },
    { "F", RETROK_f, 2 }, { "G", RETROK_g, 2 }, { "H", RETROK_h, 2 }, { "J", RETROK_j, 2 },
    { "K", RETROK_k, 2 }, { "L", RETROK_l, 2 }, { ";", RETROK_SEMICOLON, 2 }, { "'", RETROK_QUOTE, 2 },
    { "Enter", RETROK_RETURN, 4 },
};
static const OskKey osk_row4[] = {
    { "Shift", RETROK_LSHIFT, 5 }, { "Z", RETROK_z, 2 }, { "X", RETROK_x, 2 }, { "C", RETROK_c, 2 },
    { "V", RETROK_v, 2 }, { "B", RETROK_b, 2 }, { "N", RETROK_n, 2 }, { "M", RETROK_m, 2 },
    { ",", RETROK_COMMA, 2 }, { ".", RETROK_PERIOD, 2 }, { "/", RETROK_SLASH, 2 }, { "Shift", RETROK_RSHIFT, 5 },
};
static const OskKey osk_row5[] = {
    { "Ctrl", RETROK_LCTRL, 4 }, { "Alt", RETROK_LALT, 3 }, { "Space", RETROK_SPACE, 12 },
    { "Alt", RETROK_RALT, 3 }, { "\x1b", RETROK_LEFT, 2 }, { "\x18", RETROK_UP, 2 },
    { "\x19", RETROK_DOWN, 2 }, { "\x1a", RETROK_RIGHT, 2 },
};

struct OskRow {
    const OskKey *keys;
    unsigned n;
};
#define OSK_ROW(r) { r, sizeof(r) / sizeof(r[0]) }
static const OskRow osk_rows[] = {
    OSK_ROW(osk_row0), OSK_ROW(osk_row1), OSK_ROW(osk_row2),
    OSK_ROW(osk_row3), OSK_ROW(osk_row4), OSK_ROW(osk_row5),
};
#define OSK_ROWS (sizeof(osk_rows) / sizeof(osk_rows[0]))

static bool osk_visible;
static unsigned osk_row = 3, osk_col = 1;
static unsigned osk_pressed;      /* the key A holds down, 0 none */
static bool osk_latched[RETROK_LAST]; /* modifiers kept down until pressed again */
static std::vector<uint32_t> osk_frame;

static bool osk_is_modifier(unsigned code)
{
    return code == RETROK_LSHIFT || code == RETROK_RSHIFT || code == RETROK_LCTRL ||
           code == RETROK_LALT || code == RETROK_RALT;
}

/* the center of a key, in half key widths times two */
static unsigned osk_center(unsigned row, unsigned col)
{
    unsigned x = 0;
    for (unsigned i = 0; i < col; i++)
        x += osk_rows[row].keys[i].w;
    return 2 * x + osk_rows[row].keys[col].w;
}

static void osk_move(int dx, int dy)
{
    if (dx) {
        const int n = (int)osk_rows[osk_row].n;
        osk_col = (unsigned)(((int)osk_col + dx + n) % n);
    }
    if (dy) {
        const unsigned c = osk_center(osk_row, osk_col);
        osk_row = (unsigned)(((int)osk_row + dy + (int)OSK_ROWS) % (int)OSK_ROWS);
        unsigned best = 0, best_d = ~0u;
        for (unsigned i = 0; i < osk_rows[osk_row].n; i++) {
            const unsigned ci = osk_center(osk_row, i);
            const unsigned d = ci > c ? ci - c : c - ci;
            if (d < best_d) {
                best_d = d;
                best = i;
            }
        }
        osk_col = best;
    }
}

static void osk_release_all(void)
{
    if (osk_pressed) {
        pad_key(osk_pressed, false);
        osk_pressed = 0;
    }
    for (unsigned c = 0; c < RETROK_LAST; c++)
        if (osk_latched[c]) {
            osk_latched[c] = false;
            pad_key(c, false);
        }
}

static void osk_press(bool down)
{
    const unsigned code = osk_rows[osk_row].keys[osk_col].code;
    if (osk_is_modifier(code)) {
        if (down) {
            osk_latched[code] = !osk_latched[code];
            pad_key(code, osk_latched[code]);
        }
        return;
    }
    if (down) {
        osk_pressed = code;
        pad_key(code, true);
    } else if (osk_pressed) {
        pad_key(osk_pressed, false);
        osk_pressed = 0;
        /* a latched modifier applies to one key */
        for (unsigned c = 0; c < RETROK_LAST; c++)
            if (osk_latched[c]) {
                osk_latched[c] = false;
                pad_key(c, false);
            }
    }
}

static void osk_fill(unsigned x0, unsigned y0, unsigned w, unsigned h, uint32_t color, bool blend)
{
    for (unsigned y = y0; y < y0 + h && y < frame_h; y++)
        for (unsigned x = x0; x < x0 + w && x < frame_w; x++) {
            uint32_t &p = osk_frame[(size_t)y * frame_w + x];
            p = blend ? ((p >> 2) & 0x3f3f3f) + color : color;
        }
}

static void osk_text(unsigned x0, unsigned y0, unsigned max_w, const char *s, unsigned scale, uint32_t color)
{
    const unsigned len = (unsigned)strlen(s);
    /* a label too wide for the key at this size is drawn at 1x */
    if (scale > 1 && len * 8 * scale > max_w) {
        y0 += 4 * (scale - 1);
        scale = 1;
    }
    unsigned tw = len * 8 * scale;
    unsigned chars = len;
    while (tw > max_w && chars > 1) {
        chars--;
        tw = chars * 8 * scale;
    }
    const unsigned left = x0 + (max_w > tw ? (max_w - tw) / 2 : 0);
    for (unsigned i = 0; i < chars; i++) {
        const uint8_t *g = &int10_font_08[(uint8_t)s[i] * 8];
        for (unsigned gy = 0; gy < 8 * scale; gy++)
            for (unsigned gx = 0; gx < 8 * scale; gx++)
                if (g[gy / scale] & (0x80 >> (gx / scale))) {
                    const unsigned x = left + i * 8 * scale + gx, y = y0 + gy;
                    if (x < frame_w && y < frame_h)
                        osk_frame[(size_t)y * frame_w + x] = color;
                }
    }
}

/* The keyboard over the bottom of the frame */
static void osk_draw(void)
{
    osk_frame = frame;
    const unsigned scale = frame_w >= 600 ? 2 : 1;
    const unsigned row_h = 12 * scale;
    const unsigned half = frame_w / 30;
    const unsigned total_h = row_h * OSK_ROWS + 2 * scale;
    if (frame_h < total_h || half == 0)
        return;
    const unsigned top = frame_h - total_h;
    const unsigned left = (frame_w - half * 30) / 2;
    osk_fill(0, top, frame_w, total_h, 0x101010, true);
    for (unsigned r = 0; r < OSK_ROWS; r++) {
        unsigned x = left;
        const unsigned y = top + scale + r * row_h;
        for (unsigned c = 0; c < osk_rows[r].n; c++) {
            const OskKey &k = osk_rows[r].keys[c];
            const unsigned w = k.w * half;
            const bool sel = r == osk_row && c == osk_col;
            const bool held = osk_latched[k.code] || (osk_pressed && osk_pressed == k.code);
            const uint32_t bg = sel ? 0xe0c040 : held ? 0x40a040 : 0x404040;
            osk_fill(x + scale, y + scale, w - 2 * scale, row_h - 2 * scale, bg, false);
            osk_text(x + scale, y + 2 * scale, w - 2 * scale, k.label, scale, sel ? 0x000000 : 0xffffff);
            x += w;
        }
    }
}

/* Repeat of a held direction: at once, then after 15 frames every 4 */
static bool osk_repeat(bool down, unsigned &held)
{
    if (!down) {
        held = 0;
        return false;
    }
    held++;
    return held == 1 || (held > 15 && (held - 15) % 4 == 0);
}

static int16_t pad_prev[16];

static bool pad_pressed(unsigned id, const int16_t *now)
{
    return now[id] && !pad_prev[id];
}

static void poll_pad(void)
{
    int16_t now[16];
    for (unsigned id = 0; id < 16; id++)
        now[id] = input_state_cb(0, RETRO_DEVICE_JOYPAD, 0, id);

    /* L3: the on-screen keyboard on and off */
    if (pad_pressed(RETRO_DEVICE_ID_JOYPAD_L3, now)) {
        osk_visible = !osk_visible;
        if (!osk_visible)
            osk_release_all();
    }

    static const struct { unsigned id, code; } keys[] = {
        { RETRO_DEVICE_ID_JOYPAD_UP, RETROK_UP }, { RETRO_DEVICE_ID_JOYPAD_DOWN, RETROK_DOWN },
        { RETRO_DEVICE_ID_JOYPAD_LEFT, RETROK_LEFT }, { RETRO_DEVICE_ID_JOYPAD_RIGHT, RETROK_RIGHT },
        { RETRO_DEVICE_ID_JOYPAD_START, RETROK_RETURN }, { RETRO_DEVICE_ID_JOYPAD_SELECT, RETROK_ESCAPE },
        { RETRO_DEVICE_ID_JOYPAD_X, RETROK_SPACE }, { RETRO_DEVICE_ID_JOYPAD_Y, RETROK_LCTRL },
        { RETRO_DEVICE_ID_JOYPAD_L, RETROK_LALT }, { RETRO_DEVICE_ID_JOYPAD_R, RETROK_LSHIFT },
    };

    if (osk_visible) {
        /* the pad drives the keyboard: its own keys up */
        for (const auto &k : keys)
            pad_key(k.code, false);
        static unsigned held_up, held_down, held_left, held_right;
        const int ax = input_state_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X);
        const int ay = input_state_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y);
        if (osk_repeat(now[RETRO_DEVICE_ID_JOYPAD_UP] || ay < -16000, held_up)) osk_move(0, -1);
        if (osk_repeat(now[RETRO_DEVICE_ID_JOYPAD_DOWN] || ay > 16000, held_down)) osk_move(0, 1);
        if (osk_repeat(now[RETRO_DEVICE_ID_JOYPAD_LEFT] || ax < -16000, held_left)) osk_move(-1, 0);
        if (osk_repeat(now[RETRO_DEVICE_ID_JOYPAD_RIGHT] || ax > 16000, held_right)) osk_move(1, 0);
        if (pad_pressed(RETRO_DEVICE_ID_JOYPAD_A, now))
            osk_press(true);
        else if (!now[RETRO_DEVICE_ID_JOYPAD_A] && pad_prev[RETRO_DEVICE_ID_JOYPAD_A])
            osk_press(false);
        /* B closes it */
        if (pad_pressed(RETRO_DEVICE_ID_JOYPAD_B, now)) {
            osk_visible = false;
            osk_release_all();
        }
        if (joystick_on) {
            JOYSTICK_Move_X(0, 0.0f);
            JOYSTICK_Move_Y(0, 0.0f);
            JOYSTICK_Button(0, 0, false);
            JOYSTICK_Button(0, 1, false);
        }
        memcpy(pad_prev, now, sizeof(pad_prev));
        return;
    }

    /* Without the joystick, the left stick is the arrow keys as the D-pad */
    int16_t keys_now[16];
    memcpy(keys_now, now, sizeof(keys_now));
    if (!joystick_on) {
        const int ax = input_state_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X);
        const int ay = input_state_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y);
        keys_now[RETRO_DEVICE_ID_JOYPAD_UP] |= ay < -16000;
        keys_now[RETRO_DEVICE_ID_JOYPAD_DOWN] |= ay > 16000;
        keys_now[RETRO_DEVICE_ID_JOYPAD_LEFT] |= ax < -16000;
        keys_now[RETRO_DEVICE_ID_JOYPAD_RIGHT] |= ax > 16000;
    }
    for (const auto &k : keys)
        pad_key(k.code, keys_now[k.id] != 0);

    if (joystick_on) {
        JOYSTICK_Enable(0, true);
        const int ax = input_state_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X);
        const int ay = input_state_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y);
        JOYSTICK_Move_X(0, ax / 32768.0f);
        JOYSTICK_Move_Y(0, ay / 32768.0f);
        JOYSTICK_Button(0, 0, now[RETRO_DEVICE_ID_JOYPAD_A] != 0);
        JOYSTICK_Button(0, 1, now[RETRO_DEVICE_ID_JOYPAD_B] != 0);
    } else {
        pad_key(RETROK_KP_ENTER, now[RETRO_DEVICE_ID_JOYPAD_A] != 0);
        pad_key(RETROK_BACKSPACE, now[RETRO_DEVICE_ID_JOYPAD_B] != 0);
    }

    /* the right stick moves the mouse, L2 and R2 its buttons */
    const int rx = input_state_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X);
    const int ry = input_state_cb(0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y);
    const int dz = 6000;
    if (rx > dz || rx < -dz || ry > dz || ry < -dz) {
        SDL_Event ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = SDL_MOUSEMOTION;
        ev.motion.xrel = (Sint16)((rx > dz || rx < -dz) ? rx / 4096 : 0);
        ev.motion.yrel = (Sint16)((ry > dz || ry < -dz) ? ry / 4096 : 0);
        SDL_PushEvent(&ev);
    }
    if (now[RETRO_DEVICE_ID_JOYPAD_L2] != pad_prev[RETRO_DEVICE_ID_JOYPAD_L2])
        push_mouse_button(SDL_BUTTON_LEFT, now[RETRO_DEVICE_ID_JOYPAD_L2] != 0);
    if (now[RETRO_DEVICE_ID_JOYPAD_R2] != pad_prev[RETRO_DEVICE_ID_JOYPAD_R2])
        push_mouse_button(SDL_BUTTON_RIGHT, now[RETRO_DEVICE_ID_JOYPAD_R2] != 0);

    memcpy(pad_prev, now, sizeof(pad_prev));
}

static void set_input_descriptors(void)
{
    static const retro_input_descriptor desc[] = {
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_UP, "Up arrow" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_DOWN, "Down arrow" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_LEFT, "Left arrow" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_RIGHT, "Right arrow" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_A, "Joystick button 1 (or Enter) / on-screen keyboard: press" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_B, "Joystick button 2 (or Backspace) / on-screen keyboard: close" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_X, "Space" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_Y, "Left Ctrl" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L, "Left Alt" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R, "Left Shift" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L2, "Mouse left button" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_R2, "Mouse right button" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_L3, "On-screen keyboard" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_START, "Enter" },
        { 0, RETRO_DEVICE_JOYPAD, 0, RETRO_DEVICE_ID_JOYPAD_SELECT, "Esc" },
        { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_X, "Joystick X" },
        { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_LEFT, RETRO_DEVICE_ID_ANALOG_Y, "Joystick Y" },
        { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_X, "Mouse X" },
        { 0, RETRO_DEVICE_ANALOG, RETRO_DEVICE_INDEX_ANALOG_RIGHT, RETRO_DEVICE_ID_ANALOG_Y, "Mouse Y" },
        { 0, 0, 0, 0, nullptr },
    };
    environ_cb(RETRO_ENVIRONMENT_SET_INPUT_DESCRIPTORS, (void *)desc);
}

/* ---- libretro API ---- */

RETRO_API unsigned retro_api_version(void)
{
    return RETRO_API_VERSION;
}

RETRO_API void retro_set_environment(retro_environment_t cb)
{
    environ_cb = cb;
    struct retro_log_callback logging;
    if (cb(RETRO_ENVIRONMENT_GET_LOG_INTERFACE, &logging))
        log_cb = logging.log;
    bool no_game = true;
    cb(RETRO_ENVIRONMENT_SET_SUPPORT_NO_GAME, &no_game);
    set_core_options(cb);
    lrvfs_init((void *)cb);
}

RETRO_API void retro_set_video_refresh(retro_video_refresh_t cb) { video_cb = cb; }
RETRO_API void retro_set_audio_sample(retro_audio_sample_t) { }
RETRO_API void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { audio_batch_cb = cb; }
RETRO_API void retro_set_input_poll(retro_input_poll_t cb) { input_poll_cb = cb; }
RETRO_API void retro_set_input_state(retro_input_state_t cb) { input_state_cb = cb; }

RETRO_API void retro_get_system_info(struct retro_system_info *info)
{
    memset(info, 0, sizeof(*info));
    info->library_name = "DOSBox-X";
#ifdef GIT_VERSION
    info->library_version = "2026.12.01 (libretro core " GIT_VERSION ")";
#else
    info->library_version = "2026.12.01";
#endif
    info->valid_extensions = "exe|com|bat|conf|img|ima|vhd|iso|cue|chd|m3u|zip|7z";
    info->need_fullpath = true;
    info->block_extract = true;
}

RETRO_API void retro_get_system_av_info(struct retro_system_av_info *info)
{
    memset(info, 0, sizeof(*info));
    info->geometry.base_width = frame_w;
    info->geometry.base_height = frame_h;
    info->geometry.max_width = 1920;
    info->geometry.max_height = 1200;
    info->geometry.aspect_ratio = 4.0f / 3.0f;
    info->timing.fps = core_fps;
    info->timing.sample_rate = CORE_RATE;
}

RETRO_API void retro_init(void)
{
    const char *dir = nullptr;
    if (environ_cb(RETRO_ENVIRONMENT_GET_SYSTEM_DIRECTORY, &dir) && dir)
        system_dir = dir;
    if (environ_cb(RETRO_ENVIRONMENT_GET_SAVE_DIRECTORY, &dir) && dir)
        save_dir = dir;
}

RETRO_API void retro_deinit(void)
{
}

RETRO_API void retro_set_controller_port_device(unsigned, unsigned) { }

RETRO_API void retro_reset(void)
{
    /* the guest reboots (as DOSBox-X's own Reboot), on the emulation
     * thread at its next frame */
    reset_requested = true;
}

RETRO_API bool retro_load_game(const struct retro_game_info *game)
{
    have_midi_interface = environ_cb(RETRO_ENVIRONMENT_GET_MIDI_INTERFACE, &midi_interface);

    static retro_keyboard_callback kb = { keyboard_event };
    environ_cb(RETRO_ENVIRONMENT_SET_KEYBOARD_CALLBACK, &kb);
    set_disk_control();
    set_input_descriptors();
    joystick_on = option_on("dosbox_x_joystick", true);
    emulated_fps = frame_rate_option();
    enum retro_pixel_format fmt = RETRO_PIXEL_FORMAT_XRGB8888;
    if (!environ_cb(RETRO_ENVIRONMENT_SET_PIXEL_FORMAT, &fmt))
        return false;

    content_path = (game && game->path) ? game->path : "";
    disk_drive = -1;
    disk_paths.clear();
    disk_ejected = false;
    if (content_path.size() > 4 && lower(content_path.substr(content_path.size() - 4)) == ".m3u") {
        disk_paths = m3u_images(content_path);
        if (disk_paths.empty()) {
            log_printf(RETRO_LOG_ERROR, "[dosbox-x] %s lists no images\n", content_path.c_str());
            return false;
        }
    }

    main_thread = co_active();
    emu_thread = co_create(8 * 1024 * 1024, emu_entry);
    if (!emu_thread)
        return false;
    frame.assign((size_t)frame_w * frame_h, 0);
    return true;
}

RETRO_API bool retro_load_game_special(unsigned, const struct retro_game_info *, size_t)
{
    return false;
}

RETRO_API void retro_unload_game(void)
{
    /* DOSBox-X quits as when its window is closed (SDL_QUIT), and runs
     * its shutdown on the emulation thread until dosbox_main returns */
    if (emu_thread && !emu_done) {
        SDL_Event ev;
        memset(&ev, 0, sizeof(ev));
        ev.type = SDL_QUIT;
        SDL_PushEvent(&ev);
        main_thread = co_active();
        for (int i = 0; i < 600 && !emu_done; i++)
            co_switch(emu_thread);
        if (!emu_done)
            log_printf(RETRO_LOG_WARN, "[dosbox-x] did not shut down\n");
    }
    if (emu_thread && emu_done) {
        co_delete(emu_thread);
        emu_thread = nullptr;
    }
}

RETRO_API unsigned retro_get_region(void) { return RETRO_REGION_NTSC; }

RETRO_API void retro_run(void)
{
    input_poll_cb();
    poll_mouse();
    poll_pad();

    /* The emulation thread comes back to the thread that runs this frame:
     * a frontend may load the game on one thread and run it on another */
    main_thread = co_active();
    if (!emu_done) {
        co_switch(emu_thread);
        frames_run++;
    }
    if (emu_done) {
        environ_cb(RETRO_ENVIRONMENT_SHUTDOWN, nullptr);
        return;
    }

    bool updated = false;
    if (environ_cb(RETRO_ENVIRONMENT_GET_VARIABLE_UPDATE, &updated) && updated) {
        emulated_fps = frame_rate_option();
        const bool was_on = joystick_on;
        joystick_on = option_on("dosbox_x_joystick", true);
        if (was_on && !joystick_on) {
            /* the stick and buttons let go */
            JOYSTICK_Move_X(0, 0.0f);
            JOYSTICK_Move_Y(0, 0.0f);
            JOYSTICK_Button(0, 0, false);
            JOYSTICK_Button(0, 1, false);
        }
    }
    double fps = 60.0;
    if (emulated_fps) {
        const double hz = LIBRETRO_RefreshRate();
        if (hz >= 40.0 && hz <= 120.0)
            fps = hz;
        else
            fps = core_fps;
    }
    if (fabs(fps - core_fps) > 0.01) {
        core_fps = fps;
        struct retro_system_av_info av;
        retro_get_system_av_info(&av);
        environ_cb(RETRO_ENVIRONMENT_SET_SYSTEM_AV_INFO, &av);
    }

    static unsigned last_w, last_h;
    if (frame_w != last_w || frame_h != last_h) {
        last_w = frame_w;
        last_h = frame_h;
        struct retro_game_geometry geom = { frame_w, frame_h, 1920, 1200, 4.0f / 3.0f };
        environ_cb(RETRO_ENVIRONMENT_SET_GEOMETRY, &geom);
    }
    if (osk_visible && !frame.empty()) {
        frame_new = false;
        osk_draw();
        video_cb(osk_frame.data(), frame_w, frame_h, frame_w * 4);
    } else if (frame_new || frame.empty()) {
        frame_new = false;
        video_cb(frame.data(), frame_w, frame_h, frame_w * 4);
    } else {
        video_cb(nullptr, frame_w, frame_h, frame_w * 4);
    }

    static double samples_frac;
    samples_frac += CORE_RATE / core_fps;
    unsigned n = (unsigned)samples_frac;
    samples_frac -= n;
    static int16_t audio[2 * 4096];
    if (n > 4096)
        n = 4096;
    MIXER_LibretroPull(audio, n);
    audio_batch_cb(audio, n);

    if (have_midi_interface && midi_interface.flush)
        midi_interface.flush();
}

bool LIBRETRO_SaveState(std::string& out);
bool LIBRETRO_LoadState(const char* data, size_t size, std::string& error);
bool LIBRETRO_StateProgramRuns(const char* data, size_t size);

static void show_message(const std::string& text)
{
    log_printf(RETRO_LOG_ERROR, "[dosbox-x] %s\n", text.c_str());
    struct retro_message_ext msg;
    memset(&msg, 0, sizeof(msg));
    msg.msg = text.c_str();
    msg.duration = 4000;
    msg.priority = 1;
    msg.level = RETRO_LOG_ERROR;
    msg.target = RETRO_MESSAGE_TARGET_OSD;
    msg.type = RETRO_MESSAGE_TYPE_NOTIFICATION;
    environ_cb(RETRO_ENVIRONMENT_SET_MESSAGE_EXT, &msg);
}

/* Save states: the machine is between frames, its thread waiting. The
 * frontend sizes its buffers by the size given, and a state's size varies a
 * little, so the largest so far with room to spare */
static size_t state_size_max;
static const size_t state_size_slack = 256 * 1024;

static bool machine_saveable(void)
{
    return emu_thread && !emu_done && frames_run > 0;
}

RETRO_API size_t retro_serialize_size(void)
{
    if (!machine_saveable())
        return 0;
    std::string state;
    if (!LIBRETRO_SaveState(state))
        return 0;
    if (state.size() + state_size_slack > state_size_max)
        state_size_max = state.size() + state_size_slack;
    return state_size_max;
}

static bool state_saved;

RETRO_API bool retro_serialize(void *data, size_t size)
{
    if (!machine_saveable() || !data)
        return false;
    state_saved = true;
    static std::string state;
    if (!LIBRETRO_SaveState(state)) {
        show_message("Cannot save the state");
        return false;
    }
    if (state.size() > size) {
        log_printf(RETRO_LOG_ERROR, "[dosbox-x] state of %u bytes, the frontend gave %u\n",
                   (unsigned)state.size(), (unsigned)size);
        return false;
    }
    memcpy(data, state.data(), state.size());
    memset((char *)data + state.size(), 0, size - state.size());
    return true;
}

/* A state picked as the content starts: its program is not running yet, so
 * the machine runs on, unseen and unheard, until it is. Not once a state was
 * saved: rewinding past a program's start must not wait for the last one */
static void run_until_program(const char *data, size_t size)
{
    if (state_saved || frames_run > 300)
        return;
    const auto start = std::chrono::steady_clock::now();
    main_thread = co_active();
    while (!emu_done && !LIBRETRO_StateProgramRuns(data, size) &&
           std::chrono::steady_clock::now() - start < std::chrono::seconds(10)) {
        co_switch(emu_thread);
        frames_run++;
        static int16_t audio[2 * 4096];
        MIXER_LibretroPull(audio, (unsigned)(CORE_RATE / core_fps));
    }
}

RETRO_API bool retro_unserialize(const void *data, size_t size)
{
    if (!machine_saveable() || !data)
        return false;
    run_until_program((const char *)data, size);
    if (!machine_saveable())
        return false;
    std::string error;
    if (!LIBRETRO_LoadState((const char *)data, size, error)) {
        show_message("Cannot load the state: " + error);
        return false;
    }
    return true;
}
RETRO_API void retro_cheat_reset(void) { }
RETRO_API void retro_cheat_set(unsigned, bool, const char *) { }
uint8_t *LIBRETRO_MemoryBase(void);
size_t LIBRETRO_MemorySize(void);

/* The machine's memory as system RAM, all of it (conventional memory first) */
RETRO_API void *retro_get_memory_data(unsigned id)
{
    return id == RETRO_MEMORY_SYSTEM_RAM ? LIBRETRO_MemoryBase() : nullptr;
}
RETRO_API size_t retro_get_memory_size(unsigned id)
{
    return id == RETRO_MEMORY_SYSTEM_RAM ? LIBRETRO_MemorySize() : 0;
}
