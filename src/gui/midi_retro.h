/* MIDI of the libretro core: a SoundFont synthesizer (TinySoundFont) and the
 * frontend's MIDI output. The MT-32 is the regular munt handler. */

#include <dirent.h>
#include <math.h>
#include <string>
#include <vector>
#include <algorithm>
#include "libretro.h"
#include "mixer.h"
#include "control.h"

const char *LIBRETRO_SystemDir(void);
/* The frontend's MIDI interface, when it offers one */
retro_midi_interface *LIBRETRO_MidiInterface(void);

/* MIDI to the frontend's MIDI output device */
class MidiHandler_retro : public MidiHandler {
public:
	const char *GetName(void) override { return "retroarch"; }
	bool Open(const char *) override {
		retro_midi_interface *m = LIBRETRO_MidiInterface();
		return m && m->output_enabled && m->output_enabled();
	}
	void PlayMsg(uint8_t *msg) override {
		static const uint8_t lengths[8] = { 3, 3, 3, 3, 2, 2, 3, 1 };
		send(msg, lengths[(msg[0] >> 4) & 7]);
	}
	void PlaySysex(uint8_t *sysex, Bitu len) override { send(sysex, (size_t)len); }
	void ListAll(Program *base) override { base->WriteOut("  The frontend's MIDI output\n"); }
private:
	static void send(const uint8_t *data, size_t len) {
		retro_midi_interface *m = LIBRETRO_MidiInterface();
		if (!m || !m->write)
			return;
		for (size_t i = 0; i < len; i++)
			m->write(data[i], 0);
	}
};

static MidiHandler_retro Midi_retro;

#define TSF_IMPLEMENTATION
#define TSF_STATIC
#include "../libs/tsf/tsf.h"

/* General MIDI from a SoundFont (.sf2): midiconfig names it, or the first
 * one in the system directory is used */
class MidiHandler_soundfont : public MidiHandler {
public:
	const char *GetName(void) override { return "soundfont"; }

	bool Open(const char *conf) override {
		if (synth)
			return false;
		const std::string path = find(conf ? conf : "");
		if (path.empty())
			return false;
		synth = tsf_load_filename(path.c_str());
		if (!synth) {
			LOG_MSG("MIDI: cannot load the SoundFont %s", path.c_str());
			return false;
		}
		tsf_set_output(synth, TSF_STEREO_INTERLEAVED, Rate, 0.0f);
		tsf_set_max_voices(synth, 256);
		reset();
		channel = MIXER_AddChannel(callback, Rate, "SOUNDFONT");
		channel->Enable(true);
		info = "SoundFont: " + path;
		LOG_MSG("MIDI: SoundFont %s", path.c_str());
		return true;
	}

	void Close(void) override {
		if (!synth)
			return;
		if (channel) {
			channel->Enable(false);
			MIXER_DelChannel(channel);
			channel = nullptr;
		}
		tsf_close(synth);
		synth = nullptr;
	}

	void PlayMsg(uint8_t *msg) override {
		const int ch = msg[0] & 0x0f;
		switch (msg[0] & 0xf0) {
		case 0x80: tsf_channel_note_off(synth, ch, msg[1]); break;
		case 0x90:
			if (msg[2])
				tsf_channel_note_on(synth, ch, msg[1], msg[2] / 127.0f);
			else
				tsf_channel_note_off(synth, ch, msg[1]);
			break;
		case 0xb0: tsf_channel_midi_control(synth, ch, msg[1], msg[2]); break;
		case 0xc0: tsf_channel_set_presetnumber(synth, ch, msg[1], ch == 9); break;
		case 0xe0: tsf_channel_set_pitchwheel(synth, ch, msg[1] | (msg[2] << 7)); break;
		}
	}

	void PlaySysex(uint8_t *sysex, Bitu len) override {
		/* GM, GS and XG resets */
		static const uint8_t gm[] = { 0xf0, 0x7e, 0x7f, 0x09, 0x01 };
		static const uint8_t gs[] = { 0xf0, 0x41, 0x10, 0x42, 0x12, 0x40, 0x00, 0x7f };
		static const uint8_t xg[] = { 0xf0, 0x43, 0x10, 0x4c, 0x00, 0x00, 0x7e };
		if ((len >= sizeof(gm) && !memcmp(sysex, gm, sizeof(gm))) ||
		    (len >= sizeof(gs) && !memcmp(sysex, gs, sizeof(gs))) ||
		    (len >= sizeof(xg) && !memcmp(sysex, xg, sizeof(xg))))
			reset();
	}

	void ListAll(Program *base) override { base->WriteOut("  %s\n", info.c_str()); }

private:
	static constexpr int Rate = 44100;
	static tsf *synth;
	static MixerChannel *channel;
	std::string info;

	static void reset() {
		tsf_reset(synth);
		for (int ch = 0; ch < 16; ch++) {
			tsf_channel_set_presetnumber(synth, ch, 0, ch == 9);
			tsf_channel_set_volume(synth, ch, powf(100.0f / 127.0f, 3.0f));
		}
	}

	static void callback(Bitu len) {
		int16_t *out = (int16_t *)MixTemp;
		const Bitu most = sizeof(MixTemp) / (2 * sizeof(int16_t));
		while (len) {
			const Bitu n = len < most ? len : most;
			tsf_render_short(synth, out, (int)n, 0);
			channel->AddSamples_s16(n, out);
			len -= n;
		}
	}

	static bool is_sf2(const std::string &name) {
		return name.size() > 4 && !strcasecmp(name.c_str() + name.size() - 4, ".sf2");
	}

	static std::string find(std::string conf) {
		const std::string dir = LIBRETRO_SystemDir();
		if (!conf.empty()) {
			FILE *f = fopen(conf.c_str(), "rb");
			if (!f && !dir.empty())
				f = fopen((conf = dir + "/" + conf).c_str(), "rb");
			if (f) {
				fclose(f);
				return conf;
			}
			LOG_MSG("MIDI: SoundFont %s not found", conf.c_str());
			return "";
		}
		std::vector<std::string> names;
		if (DIR *d = opendir(dir.c_str())) {
			while (struct dirent *e = readdir(d))
				if (is_sf2(e->d_name))
					names.push_back(e->d_name);
			closedir(d);
		}
		if (names.empty())
			return "";
		std::sort(names.begin(), names.end());
		return dir + "/" + names.front();
	}
};

tsf *MidiHandler_soundfont::synth = nullptr;
MixerChannel *MidiHandler_soundfont::channel = nullptr;

static MidiHandler_soundfont Midi_soundfont;
