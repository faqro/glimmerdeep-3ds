#include "audio.hpp"
#include "save.hpp"
#include <3ds.h>
#include <algorithm>
#include <cstdio>
#include <cstring>

AudioSystem g_audio;

namespace {

// Mix levels mirror SoundSystem.ts: music element volume = 0.175 * musicVolume,
// effect volume = per-sfx base volume * sfxVolume.
constexpr int BGM_BASE_PER_1000 = 175;

// NDSP channels: 0 = music, 1..6 = looping effects, 7..23 = one-shot effects (round robin)
constexpr int CH_MUSIC = 0;
constexpr int CH_FIRST_ONESHOT = 7;
constexpr int CH_LAST = 23;

struct Clip {
    s16* data = nullptr;
    uint32_t samples = 0;
    uint32_t rate = 0;
    bool stereo = false;
};

struct SfxDef {
    const char* file;
    uint16_t vol;        // base volume x1000 (Phaser audio.volume / tone peak gain)
    uint8_t debounceMs;
    bool sfxScaled;      // multiplied by the SFX volume setting
};

SfxDef sfxDef(SfxId sfx) {
    switch (sfx) {
        case SfxId::swing:          return { "tone_swing",       140, 0,   true };
        case SfxId::shoot:          return { "tone_shoot",       90,  0,   true };
        case SfxId::enemy_shoot:    return { "tone_enemyshoot",  76,  45,  true };
        case SfxId::hit:            return { "tone_hit",         140, 0,   true };
        case SfxId::player_hurt:    return { "tone_playerhurt",  200, 0,   true };
        case SfxId::dodge:          return { "tone_dodge",       120, 0,   true };
        case SfxId::pickup:         return { "tone_pickup",      140, 0,   true };
        case SfxId::break_item:     return { "tone_break",       160, 0,   true };
        case SfxId::unlock:         return { "tone_unlock",      140, 0,   true };
        case SfxId::heal:           return { "tone_heal",        140, 0,   true };
        case SfxId::enemy_spawn:    return { "tone_enemyspawn",  180, 0,   true };
        case SfxId::explosion:      return { "explosion",        380, 60,  true };
        case SfxId::stomp:          return { "stomp",            380, 80,  true };
        case SfxId::meteor_crash:   return { "meteorcrash",      400, 80,  true };
        case SfxId::grapple_hit:    return { "grapplehit",       360, 60,  true };
        case SfxId::arrow_hit:      return { "arrowhit",         320, 40,  true };
        case SfxId::bow_draw:       return { "bowdraw",          340, 60,  true };
        case SfxId::bubble_pop:     return { "bubblepop",        340, 45,  true };
        case SfxId::heavy_slam:     return { "heavyslam",        380, 70,  true };
        case SfxId::laser_powerup:  return { "laserpowerup",     300, 180, true };
        case SfxId::lightning:      return { "lightningelectric", 360, 70, true };
        case SfxId::magic_shoot:    return { "magicshoot",       300, 45,  true };
        case SfxId::merchant_buy:   return { "merchantpurchase", 380, 80,  true };
        case SfxId::necromancy:     return { "necromancysummon", 360, 120, true };
        case SfxId::puzzle_success: return { "puzzlesuccess",    400, 200, true };
        case SfxId::slime_jump:     return { "slimejump",        280, 110, true };
        case SfxId::spore_poof:     return { "sporepoof",        300, 110, true };
        case SfxId::floor_slam:     return { "weaponfloorslam",  360, 70,  true };
        case SfxId::slash:          return { "weaponslash",      320, 45,  true };
        case SfxId::stab:           return { "weaponstab",       320, 45,  true };
        case SfxId::whip:           return { "weaponwhip",       340, 60,  true };
        case SfxId::wind_gust:      return { "windgust",         360, 0,   true };
        case SfxId::boss_awaken:    return { "bossawaken",       400, 0,   false };
        case SfxId::boss_spawn:     return { "bossspawn",        420, 0,   false };
        case SfxId::boss_dead:      return { "bossdead",         450, 0,   false };
        case SfxId::boss_laugh:     return { "bossevillaugh",    320, 0,   false };
        case SfxId::grapple_reel:   return { "grapplereel",      240, 0,   true };
        case SfxId::flamethrower:   return { "flamethrowerloop", 240, 0,   true };
        case SfxId::laser_loop:     return { "laserloop",        220, 0,   true };
        case SfxId::rain_loop:      return { "rainloop",         220, 0,   true };
        case SfxId::acid_rain_loop: return { "acidrainloop",     220, 0,   true };
        case SfxId::cicada_loop:    return { "cicadaloop",       110, 0,   true };
        default:                    return { "tone_swing",       140, 0,   true };
    }
}

Clip s_clips[static_cast<int>(SfxId::COUNT)];
ndspWaveBuf s_waves[CH_LAST + 1];
int s_nextOneShot = CH_FIRST_ONESHOT;
int s_clipsLoaded = 0;

float effVolume(const SfxDef& d) {
    float v = (float)d.vol / 1000.0f;
    if (d.sfxScaled) v *= (float)g_save.settings().sfxVolume / 100.0f;
    if (g_save.settings().muted) v = 0.0f;
    return v > 1.0f ? 1.0f : v;
}

// Reads a RIFF/WAVE PCM16 file; returns false for anything else.
bool readWavHeader(FILE* f, Clip& clip, long& dataPos, uint32_t& dataBytes) {
    char riff[12];
    if (std::fread(riff, 1, 12, f) != 12 || std::memcmp(riff, "RIFF", 4) != 0 || std::memcmp(riff + 8, "WAVE", 4) != 0) return false;
    bool haveFmt = false;
    for (;;) {
        char id[4];
        uint32_t size;
        if (std::fread(id, 1, 4, f) != 4 || std::fread(&size, 4, 1, f) != 1) return false;
        if (std::memcmp(id, "fmt ", 4) == 0) {
            uint16_t fmt, ch, bits;
            uint32_t rate;
            uint8_t raw[16];
            if (size < 16 || std::fread(raw, 1, 16, f) != 16) return false;
            std::memcpy(&fmt, raw, 2);
            std::memcpy(&ch, raw + 2, 2);
            std::memcpy(&rate, raw + 4, 4);
            std::memcpy(&bits, raw + 14, 2);
            if (fmt != 1 || bits != 16 || ch < 1 || ch > 2) return false;
            clip.rate = rate;
            clip.stereo = ch == 2;
            haveFmt = true;
            if (size > 16) std::fseek(f, (long)size - 16, SEEK_CUR);
        } else if (std::memcmp(id, "data", 4) == 0) {
            if (!haveFmt) return false;
            dataPos = std::ftell(f);
            dataBytes = size;
            return true;
        } else {
            std::fseek(f, (long)size + (long)(size & 1), SEEK_CUR);
        }
    }
}

bool loadClip(const char* path, Clip& clip) {
    FILE* f = std::fopen(path, "rb");
    if (!f) return false;
    long pos = 0;
    uint32_t bytes = 0;
    bool ok = readWavHeader(f, clip, pos, bytes);
    if (ok) {
        clip.data = (s16*)linearAlloc(bytes);
        ok = clip.data != nullptr;
    }
    if (ok) {
        const size_t got = std::fread(clip.data, 1, bytes, f);
        clip.samples = (uint32_t)(got / (clip.stereo ? 4 : 2));
        DSP_FlushDataCache(clip.data, bytes);
    }
    std::fclose(f);
    return ok;
}

void startClip(int ch, const Clip& clip, float vol, bool loop) {
    if (!clip.data) return;
    ndspChnReset(ch);
    ndspChnSetInterp(ch, NDSP_INTERP_LINEAR);
    ndspChnSetRate(ch, (float)clip.rate);
    ndspChnSetFormat(ch, clip.stereo ? NDSP_FORMAT_STEREO_PCM16 : NDSP_FORMAT_MONO_PCM16);
    float mix[12] = {};
    mix[0] = mix[1] = vol;
    ndspChnSetMix(ch, mix);
    ndspWaveBuf& wb = s_waves[ch];
    std::memset(&wb, 0, sizeof(wb));
    wb.data_vaddr = clip.data;
    wb.nsamples = clip.samples;
    wb.looping = loop;
    ndspChnWaveBufAdd(ch, &wb);
}

void setChannelVolume(int ch, float vol) {
    float mix[12] = {};
    mix[0] = mix[1] = vol;
    ndspChnSetMix(ch, mix);
}

// Looping effect (HTMLAudioElement.loop equivalent). The boss laugh instead replays after a pause once it has finished.
struct LoopFx {
    SfxId sfx;
    int channel;
    int gapFrames = 0;
    bool active = false;
    bool playing = false;
    uint32_t nextFrame = 0;
};

LoopFx s_flame{ SfxId::flamethrower, 1 };
LoopFx s_laser{ SfxId::laser_loop, 2 };
LoopFx s_grapple{ SfxId::grapple_reel, 3 };
LoopFx s_cicada{ SfxId::cicada_loop, 4 };
LoopFx s_rain{ SfxId::rain_loop, 5 };
LoopFx s_laugh{ SfxId::boss_laugh, 6, 60 }; // 1000 ms between laughs
int s_rainFadeMs = 0;                       // 0..800, rain fades in/out over 800 ms
float s_rainSentVol = -1.0f;
bool s_rainAcid = false;
uint32_t s_frame = 0;
constexpr int RAIN_FADE_TOTAL_MS = 800;

void startLoop(LoopFx& l, float volOverride = -1.0f) {
    const SfxDef d = sfxDef(l.sfx);
    const Clip& clip = s_clips[static_cast<int>(l.sfx)];
    startClip(l.channel, clip, volOverride >= 0.0f ? volOverride : effVolume(d), l.gapFrames == 0);
    l.playing = clip.data != nullptr;
    l.nextFrame = s_frame + (clip.rate ? (clip.samples * 60u) / clip.rate : 0u) + (uint32_t)l.gapFrames;
}

void stopLoop(LoopFx& l) {
    if (l.playing) ndspChnReset(l.channel);
    l.playing = false;
    l.active = false;
}

void tickLoop(LoopFx& l) {
    if (!l.active) return;
    if (!l.playing || (l.gapFrames && s_frame >= l.nextFrame)) startLoop(l);
}

void setSimpleLoop(LoopFx& l, bool active, bool ready) {
    if (!ready || l.active == active) return;
    l.active = active;
    if (active) startLoop(l);
    else if (l.playing) { ndspChnReset(l.channel); l.playing = false; }
}

float rainVolume() {
    float v = 0.22f * (float)g_save.settings().sfxVolume / 100.0f;
    if (g_save.settings().muted) v = 0.0f;
    return v * (float)s_rainFadeMs / RAIN_FADE_TOTAL_MS;
}

// ---- Music (streamed from RomFS) ----
constexpr uint32_t BGM_CHUNK_SAMPLES = 4096; // 256 ms per buffer at 16 kHz
constexpr int BGM_BUFFERS = 3;
constexpr int TRACK_COUNT = static_cast<int>(MusicTrack::none);

struct Stream {
    FILE* file = nullptr;
    long dataStart = 0;
    long dataEnd = 0;
    uint32_t rate = 16000;
};

Stream s_streams[TRACK_COUNT];
long s_trackPos[TRACK_COUNT];
Stream* s_cur = nullptr;
s16* s_bgmBuf[BGM_BUFFERS] = {};
ndspWaveBuf s_bgmWave[BGM_BUFFERS];
float s_bgmVolume = 0.0f;

const char* trackToPath(MusicTrack t) {
    switch (t) {
        case MusicTrack::menu:      return "romfs:/bgm/menutheme.wav";
        case MusicTrack::normal:    return "romfs:/bgm/lakeshrine.wav";
        case MusicTrack::boss:      return "romfs:/bgm/suspicious.wav";
        case MusicTrack::darkcave:  return "romfs:/bgm/darkcave.wav";
        case MusicTrack::nyar_boss: return "romfs:/bgm/bossmusic.wav";
        case MusicTrack::credits:   return "romfs:/bgm/credittheme.wav";
        default: return nullptr;
    }
}

void applyBgmVolume() {
    const auto& s = g_save.settings();
    s_bgmVolume = s.muted ? 0.0f : ((float)s.musicVolume * BGM_BASE_PER_1000) / (100.0f * 1000.0f);
    if (s_cur) setChannelVolume(CH_MUSIC, s_bgmVolume);
}

void fillBgmBuffer(int i) {
    s16* out = s_bgmBuf[i];
    size_t want = BGM_CHUNK_SAMPLES;
    size_t got = 0;
    while (got < want && s_cur && s_cur->file) {
        const long remaining = (s_cur->dataEnd - std::ftell(s_cur->file)) / 2;
        if (remaining <= 0) {
            std::fseek(s_cur->file, s_cur->dataStart, SEEK_SET); // loop
            continue;
        }
        const size_t n = std::fread(out + got, 2, std::min<size_t>(want - got, (size_t)remaining), s_cur->file);
        if (n == 0) break;
        got += n;
    }
    if (got < want) std::memset(out + got, 0, (want - got) * 2);
    DSP_FlushDataCache(out, BGM_CHUNK_SAMPLES * 2);
    ndspWaveBuf& wb = s_bgmWave[i];
    std::memset(&wb, 0, sizeof(wb));
    wb.data_vaddr = out;
    wb.nsamples = BGM_CHUNK_SAMPLES;
    ndspChnWaveBufAdd(CH_MUSIC, &wb);
}

void startStream(Stream& st) {
    s_cur = &st;
    ndspChnReset(CH_MUSIC);
    ndspChnSetInterp(CH_MUSIC, NDSP_INTERP_LINEAR);
    ndspChnSetRate(CH_MUSIC, (float)st.rate);
    ndspChnSetFormat(CH_MUSIC, NDSP_FORMAT_MONO_PCM16);
    setChannelVolume(CH_MUSIC, s_bgmVolume);
    for (int i = 0; i < BGM_BUFFERS; i++) {
        s_bgmWave[i].status = NDSP_WBUF_DONE;
        fillBgmBuffer(i);
    }
}

void pumpStream() {
    if (!s_cur) return;
    for (int i = 0; i < BGM_BUFFERS; i++) {
        if (s_bgmWave[i].status == NDSP_WBUF_DONE) fillBgmBuffer(i);
    }
}

} // namespace

bool AudioSystem::init() {
    for (auto& p : s_trackPos) p = -1;
    const Result dspRes = ndspInit();
    if (R_FAILED(dspRes)) {
        std::snprintf(diag_[0], sizeof(diag_[0]), "NO DSP %08lX", (unsigned long)dspRes);
        std::snprintf(diag_[1], sizeof(diag_[1]), "DUMP dspfirm.cdc TO SD:/3DS");
        return false;
    }
    ndspSetOutputMode(NDSP_OUTPUT_STEREO);
    for (int ch = 0; ch <= CH_LAST; ch++) {
        ndspChnReset(ch);
        s_waves[ch].status = NDSP_WBUF_DONE;
    }
    ready_ = true;

    int failed = 0;
    for (int i = 0; i < static_cast<int>(SfxId::COUNT); i++) {
        const SfxDef d = sfxDef(static_cast<SfxId>(i));
        char path[96];
        std::snprintf(path, sizeof(path), "romfs:/sfx/%s.wav", d.file);
        // Several ids share one file: reuse the data that was already loaded
        bool shared = false;
        for (int j = 0; j < i && !shared; j++) {
            if (std::strcmp(sfxDef(static_cast<SfxId>(j)).file, d.file) == 0) { s_clips[i] = s_clips[j]; shared = true; }
        }
        if (shared) continue;
        if (loadClip(path, s_clips[i])) s_clipsLoaded++;
        else failed++;
    }
    for (int i = 0; i < BGM_BUFFERS; i++) s_bgmBuf[i] = (s16*)linearAlloc(BGM_CHUNK_SAMPLES * 2);
    std::snprintf(diag_[0], sizeof(diag_[0]), "NDSP OK");
    std::snprintf(diag_[1], sizeof(diag_[1]), "ROMFS FX %d LOADED %d FAILED", s_clipsLoaded, failed);
    applySettings();
    return true;
}

void AudioSystem::shutdown() {
    if (!ready_) return;
    ready_ = false;
    ndspExit();
}

void AudioSystem::applySettings() {
    applyBgmVolume();
    if (!ready_) return;
    // Live volume updates for running loops (settingsSystem.onChange in SoundSystem.ts)
    LoopFx* loops[] = { &s_flame, &s_laser, &s_grapple, &s_cicada, &s_laugh };
    for (LoopFx* l : loops) {
        if (l->playing) setChannelVolume(l->channel, effVolume(sfxDef(l->sfx)));
    }
    if (s_rain.playing) { s_rainSentVol = rainVolume(); setChannelVolume(s_rain.channel, s_rainSentVol); }
}

void AudioSystem::setMusicTrack(MusicTrack track) {
    if (track == currentTrack_) return;

    if (currentTrack_ != MusicTrack::none && s_cur && s_cur->file) {
        s_trackPos[static_cast<int>(currentTrack_)] = std::ftell(s_cur->file);
    }
    const MusicTrack prev = currentTrack_;
    currentTrack_ = track;

    // The laugh loop only accompanies the final boss theme
    if (prev == MusicTrack::nyar_boss) stopBossLaughLoop();

    if (!ready_) return;
    ndspChnReset(CH_MUSIC);
    s_cur = nullptr;
    if (track == MusicTrack::none) return;

    Stream& st = s_streams[static_cast<int>(track)];
    if (!st.file) {
        const char* path = trackToPath(track);
        if (!path) return;
        st.file = std::fopen(path, "rb");
        if (!st.file) return;
        Clip info;
        long pos = 0;
        uint32_t bytes = 0;
        if (!readWavHeader(st.file, info, pos, bytes) || info.stereo) { std::fclose(st.file); st.file = nullptr; return; }
        st.rate = info.rate;
        st.dataStart = pos;
        st.dataEnd = pos + (long)bytes;
    }

    // boss / nyar_boss / credits restart from the beginning; other tracks resume where they were paused
    const bool restart = (track == MusicTrack::boss || track == MusicTrack::nyar_boss || track == MusicTrack::credits);
    long pos = restart ? st.dataStart : s_trackPos[static_cast<int>(track)];
    if (pos < st.dataStart || pos >= st.dataEnd) pos = st.dataStart;
    std::fseek(st.file, pos, SEEK_SET);
    startStream(st);
}

void AudioSystem::update() {
    frameCounter_++;
    if (!ready_) return;
    pumpStream();

    s_frame = frameCounter_;
    tickLoop(s_flame);
    tickLoop(s_laser);
    tickLoop(s_grapple);
    tickLoop(s_cicada);
    tickLoop(s_laugh);

    // Rain fades in/out over 800 ms and keeps fading after the gameplay scene has left
    if (s_rain.active && s_rainFadeMs < RAIN_FADE_TOTAL_MS) {
        s_rainFadeMs += 17;
        if (s_rainFadeMs > RAIN_FADE_TOTAL_MS) s_rainFadeMs = RAIN_FADE_TOTAL_MS;
    } else if (!s_rain.active && s_rainFadeMs > 0) {
        s_rainFadeMs -= 17;
        if (s_rainFadeMs < 0) s_rainFadeMs = 0;
    }
    if (s_rain.active || s_rainFadeMs > 0) {
        const SfxId wantRain = s_rainAcid ? SfxId::acid_rain_loop : SfxId::rain_loop;
        if (s_rain.sfx != wantRain) {
            if (s_rain.playing) { ndspChnReset(s_rain.channel); s_rain.playing = false; }
            s_rain.sfx = wantRain;
        }
        const float vol = rainVolume();
        if (!s_rain.playing) {
            startLoop(s_rain, vol);
            s_rainSentVol = vol;
        } else if (vol != s_rainSentVol) {
            setChannelVolume(s_rain.channel, vol);
            s_rainSentVol = vol;
        }
    } else if (s_rain.playing) {
        ndspChnReset(s_rain.channel);
        s_rain.playing = false;
    }
}

void AudioSystem::playSfx(SfxId sfx) {
    if (!ready_ || g_save.settings().muted) return;
    // Loop effects are driven by their set*Active() state only (SoundSystem has no one-shot for them)
    if (sfx == SfxId::grapple_reel || sfx == SfxId::flamethrower || sfx == SfxId::laser_loop ||
        sfx == SfxId::rain_loop || sfx == SfxId::acid_rain_loop || sfx == SfxId::cicada_loop || sfx == SfxId::boss_laugh) return;
    const SfxDef d = sfxDef(sfx);
    if (d.sfxScaled && g_save.settings().sfxVolume == 0) return;
    int idx = static_cast<int>(sfx);
    if (d.debounceMs) {
        if (lastSfxFrame_[idx] != 0 && ((frameCounter_ - lastSfxFrame_[idx]) * 1000u) / 60u < d.debounceMs) return;
        lastSfxFrame_[idx] = frameCounter_;
    }
    const int ch = s_nextOneShot;
    s_nextOneShot = ch == CH_LAST ? CH_FIRST_ONESHOT : ch + 1;
    startClip(ch, s_clips[idx], effVolume(d), false);
}

void AudioSystem::stopAllGameplayLoops() {
    setRainActive(false);
    setCicadaActive(false);
    setFlamethrowerActive(false);
    setLaserActive(false);
    setGrappleReelActive(false);
}

void AudioSystem::setRainActive(bool active, bool acid) {
    if (!ready_) return;
    s_rain.active = active;
    if (active) s_rainAcid = acid;
}

void AudioSystem::setCicadaActive(bool active) { setSimpleLoop(s_cicada, active, ready_); }
void AudioSystem::setFlamethrowerActive(bool active) { setSimpleLoop(s_flame, active, ready_); }
void AudioSystem::setLaserActive(bool active) { setSimpleLoop(s_laser, active, ready_); }
void AudioSystem::setGrappleReelActive(bool active) { setSimpleLoop(s_grapple, active, ready_); }

void AudioSystem::updateAmbient(bool rainActive, bool cicadaActive, bool acidRain) {
    setRainActive(rainActive, acidRain);
    setCicadaActive(cicadaActive);
}

void AudioSystem::startBossLaughLoop() {
    if (!ready_ || s_laugh.active) return;
    s_laugh.active = true;
    startLoop(s_laugh);
}

void AudioSystem::stopBossLaughLoop() {
    if (!ready_) return;
    stopLoop(s_laugh);
}
