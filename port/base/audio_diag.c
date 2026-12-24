/* The outputs as numbers: the frame telemetry's sound part (frame_diag.h) and the bundle's audio_diag.json (audio_ring.h). */
#include "audio_out_priv.h"
#include "audio_ring.h"
#include "frame_diag.h"
#include "scene_json.h"

void audio_out_snapshot(SoundSnapshot *p)
{
    *p = (SoundSnapshot){0};
    for (int i = 0; i < MAX_OUTS; i++) {
        AudioOut *a = &g_outs[i];
        if (!SDL_GetAtomicInt(&a->active)) continue;
        double peak = SDL_GetAtomicInt(&a->peak) * 1e-6;
        if (peak > p->peak) p->peak = peak;
        p->clipped += (u32)SDL_GetAtomicInt(&a->clipped);
        p->gaps += (u32)SDL_GetAtomicInt(&a->gaps);
        p->gap_us += (u32)SDL_GetAtomicInt(&a->gap_us);
        int ms = SDL_GetAtomicInt(&a->queued_ms);
        if (ms >= p->queued_ms) {
            p->queued_ms = ms;
            p->trim_pct = SDL_GetAtomicInt(&a->trim_ppm) * 0.0001;
            p->ppm = SDL_GetAtomicInt(&a->ppm);
        }
    }
}

int audio_shot_take(AudioShot *s)
{
    int ok = audio_ring_snapshot(s);
    s->holds = audio_out_holds(), s->muted = audio_out_muted(), s->volume = audio_volume();
    return ok;
}

void audio_diag_json(Json *j, const AudioShot *s)
{
    SDL_AudioSpec spec = {0};
    const char *driver = SDL_GetCurrentAudioDriver();
    int comma = 0;
    json_put(j, "{\n  \"format\": \"port_audio_diag_v1\",\n  \"driver\": ");
    json_str(j, driver ? driver : "", 64);
    json_f(j, ",\n  \"capture_source\": \"%s\",\n  \"capture_seconds\": %.3f,\n  \"capture_rate\": %u,\n  \"outputs_mixed\": %u,"
              "\n  \"rms\": %.6f,\n  \"peak\": %.6f,\n  \"user_volume_pct\": %d,\n  \"user_muted\": %s,\n  \"hold_mask\": %d,\n  \"streams\": [",
           !s->pcm ? "none" : s->premix ? "game_samples" : "device_mix", s->rate ? (double)s->frames / s->rate : 0.0, s->rate,
           s->rings, s->rms, s->peak, s->volume, s->muted ? "true" : "false", s->holds);
    for (int i = 0; i < MAX_OUTS; i++) {
        AudioOut *a = &g_outs[i];
        if (!SDL_GetAtomicInt(&a->active)) continue;
        u32 ms = (u32)SDL_GetAtomicInt(&a->put_ms);
        if (!a->stream || !SDL_GetAudioDeviceFormat(SDL_GetAudioStreamDevice(a->stream), &spec, NULL)) spec.freq = spec.channels = 0;
        json_f(j, "%s\n    {\"stream\":%d,\"rate\":%u,\"channels\":%u,\"float\":%s,\"pull\":%s,\"device_rate\":%d,\"device_channels\":%d,"
                  "\"gain\":%.3f,\"queued_ms\":%d,\"frames_put\":%u,\"underruns\":%d,\"underrun_ms\":%.1f,\"clipped_samples\":%d,"
                  "\"peak\":%.6f,\"last_put_ms_ago\":", comma++ ? "," : "", i, a->rate, a->channels, a->is_float ? "true" : "false",
               a->need ? "true" : "false", spec.freq, spec.channels, (double)a->gain, SDL_GetAtomicInt(&a->queued_ms),
               (u32)SDL_GetAtomicInt(&a->put), SDL_GetAtomicInt(&a->gaps), SDL_GetAtomicInt(&a->gap_us) / 1000.0,
               SDL_GetAtomicInt(&a->clipped), SDL_GetAtomicInt(&a->peak) * 1e-6);
        if (ms) json_f(j, "%u}", (u32)SDL_GetTicks() - ms);
        else json_put(j, "null}");
    }
    json_f(j, "%s],\n  \"total_underrun_gaps\": %u,\n  \"underruns\": [", comma ? "\n  " : "", s->gaps_seen);
    for (u32 i = 0; i < s->gap_n; i++)
        json_f(j, "%s\n    {\"vblank\":%u,\"wall_ms\":%u,\"gap_ms\":%.1f,\"stream\":%d}", i ? "," : "", s->gaps[i].vblank,
               s->gaps[i].wall_ms, s->gaps[i].us / 1000.0, s->gaps[i].slot);
    json_f(j, "%s],\n  \"note\": \"device_mix: as heard, with the player's volume taken out; game_samples: muted or silent, so as the "
              "game made it. Sound under a menu or a pause is not kept. A gap is the device playing silence mid-sound.\"\n}\n",
           s->gap_n ? "\n  " : "");
}
