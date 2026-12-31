#pragma once
#ifndef _WIN32
#include <SDL2/SDL.h>
#include <SDL2/SDL_ttf.h>
#include <alsa/asoundlib.h>
#include <pthread.h>
#include <unistd.h>
#include <cstdint>
#include <cstring>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <algorithm>

using COLORREF = uint32_t;
using WPARAM   = SDL_Keycode;
using HWND     = SDL_Window*;
using HANDLE   = void*;
using LPSTR    = char*;
using DWORD    = uint32_t;
using DWORD_PTR = uintptr_t;
using UINT     = unsigned int;
using MMRESULT = int;

struct HDC { SDL_Renderer* ren; TTF_Font* font; SDL_Color color; };
struct RECT { int left, top, right, bottom; };

inline COLORREF RGB(uint8_t r, uint8_t g, uint8_t b) { return (uint32_t(r) << 16) | (uint32_t(g) << 8) | uint32_t(b); }
inline void Sleep(uint32_t ms) { SDL_Delay(ms); }
inline void GetClientRect(HWND, RECT* r) { *r = {0, 0, 635, 580}; }
inline void SetBkMode(HDC&, int) {}
inline void SetTextColor(HDC& hdc, COLORREF c) { hdc.color = { uint8_t((c >> 16) & 0xFF), uint8_t((c >> 8) & 0xFF), uint8_t(c & 0xFF), 255 }; }
inline void TextOutA(HDC& hdc, int x, int y, const char* txt, int len) {
    if (!txt || len <= 0 || !hdc.font) return;
    std::string s(txt, len);
    SDL_Surface* surf = TTF_RenderText_Blended(hdc.font, s.c_str(), hdc.color);
    if (!surf) return;
    SDL_Texture* tex = SDL_CreateTextureFromSurface(hdc.ren, surf);
    SDL_Rect dst{ x, y, surf->w, surf->h };
    SDL_RenderCopy(hdc.ren, tex, nullptr, &dst);
    SDL_DestroyTexture(tex);
    SDL_FreeSurface(surf);
}

// Win32 thread/event stubs
#define THREAD_PRIORITY_TIME_CRITICAL 0
inline pthread_t GetCurrentThread() { return pthread_self(); }
inline void SetThreadPriority(pthread_t, int) {}
inline HANDLE CreateEventA(void*, bool, bool, const char*) { return reinterpret_cast<HANDLE>(1); }
inline void CloseHandle(HANDLE) {}
inline DWORD WaitForSingleObject(HANDLE, DWORD) { return 0; }

// Win32 waveOut -> Linux ALSA shim
#define WAVE_FORMAT_PCM 1
#define WAVE_MAPPER ((UINT)-1)
#define CALLBACK_EVENT 0x00050000
#define MMSYSERR_NOERROR 0
#define WHDR_DONE 0x00000001

struct WAVEFORMATEX {
    uint16_t wFormatTag, nChannels;
    uint32_t nSamplesPerSec, nAvgBytesPerSec;
    uint16_t nBlockAlign, wBitsPerSample, cbSize;
};

struct WAVEHDR {
    LPSTR lpData;
    DWORD dwBufferLength, dwBytesRecorded;
    DWORD_PTR dwUser;
    DWORD dwFlags, dwLoops;
    WAVEHDR* lpNext;
    DWORD_PTR reserved;
};

using HWAVEOUT = snd_pcm_t*;

inline bool g_ren_4ch_out = false;

inline MMRESULT waveOutOpen(HWAVEOUT* phwo, UINT, const WAVEFORMATEX* pwfx, DWORD_PTR, DWORD_PTR, DWORD) {
    int err = snd_pcm_open(phwo, "plughw:1,0", SND_PCM_STREAM_PLAYBACK, 0);
    if (err == 0) {
        err = snd_pcm_set_params(*phwo, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
                                 4, pwfx->nSamplesPerSec, 1, 40000);
        if (err == 0) {
            g_ren_4ch_out = true;
            std::fprintf(stderr, "[AUDIO] Playback READY on MPC Renaissance (plughw:1,0 4ch)\n");
            return MMSYSERR_NOERROR;
        }
        std::fprintf(stderr, "[AUDIO] plughw:1,0 set_params failed: %s\n", snd_strerror(err));
        snd_pcm_close(*phwo);
    } else {
        std::fprintf(stderr, "[AUDIO] plughw:1,0 open failed: %s\n", snd_strerror(err));
    }
    g_ren_4ch_out = false;
    if (snd_pcm_open(phwo, "default", SND_PCM_STREAM_PLAYBACK, 0) < 0) return -1;
    if (snd_pcm_set_params(*phwo, SND_PCM_FORMAT_S16_LE, SND_PCM_ACCESS_RW_INTERLEAVED,
                           pwfx->nChannels, pwfx->nSamplesPerSec, 1, 25000) < 0) {
        snd_pcm_close(*phwo);
        return -1;
    }
    return MMSYSERR_NOERROR;
}
inline MMRESULT waveOutPrepareHeader(HWAVEOUT, WAVEHDR* pwh, UINT) { pwh->dwFlags |= WHDR_DONE; return MMSYSERR_NOERROR; }
inline MMRESULT waveOutUnprepareHeader(HWAVEOUT, WAVEHDR*, UINT) { return MMSYSERR_NOERROR; }
inline MMRESULT waveOutWrite(HWAVEOUT hwo, WAVEHDR* pwh, UINT) {
    snd_pcm_uframes_t frames = pwh->dwBufferLength / 4;
    if (g_ren_4ch_out) {
        static int16_t buf4[2048 * 4];
        const int16_t* src = reinterpret_cast<const int16_t*>(pwh->lpData);
        snd_pcm_uframes_t n = std::min<snd_pcm_uframes_t>(frames, 2048);
        for (snd_pcm_uframes_t i = 0; i < n; ++i) {
            int16_t l = src[i * 2], r = src[i * 2 + 1];
            buf4[i * 4 + 0] = l; buf4[i * 4 + 1] = r;
            buf4[i * 4 + 2] = l; buf4[i * 4 + 3] = r;
        }
        snd_pcm_sframes_t wr = snd_pcm_writei(hwo, buf4, n);
        if (wr < 0) snd_pcm_recover(hwo, (int)wr, 1);
    } else {
        snd_pcm_sframes_t wr = snd_pcm_writei(hwo, pwh->lpData, frames);
        if (wr < 0) snd_pcm_recover(hwo, (int)wr, 1);
    }
    pwh->dwFlags |= WHDR_DONE;
    return MMSYSERR_NOERROR;
}
inline MMRESULT waveOutReset(HWAVEOUT hwo) { snd_pcm_drop(hwo); return MMSYSERR_NOERROR; }
inline MMRESULT waveOutClose(HWAVEOUT hwo) { snd_pcm_close(hwo); return MMSYSERR_NOERROR; }

// Win32 File Dialog -> Zenity shim
#define MAX_PATH 1024
#define OFN_FILEMUSTEXIST 1
#define OFN_PATHMUSTEXIST 2
#define OFN_NOCHANGEDIR 4
struct OPENFILENAMEA {
    DWORD lStructSize; HWND hwndOwner; void* hInstance;
    const char* lpstrFilter; char* lpstrCustomFilter; DWORD nMaxCustFilter, nFilterIndex;
    char* lpstrFile; DWORD nMaxFile; char* lpstrFileTitle; DWORD nMaxFileTitle;
    const char* lpstrInitialDir; const char* lpstrTitle; DWORD Flags;
};
inline bool GetOpenFileNameA(OPENFILENAMEA* ofn) {
    FILE* pipe = popen("zenity --file-selection --title=\"Select WAV Sample\" --file-filter=\"*.wav *.WAV\" 2>/dev/null", "r");
    if (!pipe) return false;
    bool ok = false;
    if (fgets(ofn->lpstrFile, ofn->nMaxFile, pipe)) {
        size_t len = std::strlen(ofn->lpstrFile);
        while (len > 0 && (ofn->lpstrFile[len-1] == '\n' || ofn->lpstrFile[len-1] == '\r')) ofn->lpstrFile[--len] = '\0';
        ok = (len > 0);
    }
    pclose(pipe);
    return ok;
}

#define TRANSPARENT 1
#define FALSE 0
#define TRUE 1
#define VK_LEFT SDLK_LEFT
#define VK_RIGHT SDLK_RIGHT
#define VK_UP SDLK_UP
#define VK_DOWN SDLK_DOWN
#define VK_PRIOR SDLK_PAGEUP
#define VK_NEXT SDLK_PAGEDOWN
#define VK_SPACE SDLK_SPACE
#define VK_TAB SDLK_TAB
#define VK_F1 SDLK_F1
#define VK_F2 SDLK_F2
#define VK_F3 SDLK_F3
#define VK_F4 SDLK_F4
#define VK_F5 SDLK_F5
#define VK_F6 SDLK_F6
#define VK_OEM_COMMA SDLK_COMMA
#define VK_OEM_PERIOD SDLK_PERIOD
#define VK_OEM_1 SDLK_SEMICOLON
#define VK_OEM_PLUS SDLK_EQUALS
#define VK_OEM_MINUS SDLK_MINUS
#define VK_OEM_4 SDLK_LEFTBRACKET
#define VK_OEM_6 SDLK_RIGHTBRACKET
#endif
