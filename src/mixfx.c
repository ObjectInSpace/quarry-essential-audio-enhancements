/* Per-bus compressor and limiter settings for spatial sound. Included by
 * qsa.c, after dialogue.c (whose bank reader and hooks it shares).
 *
 * WHY. With spatial sound the buses the mod sends to the main mix reach the
 * master as separate 7.1.4 streams, which pass its compressor and limiter
 * untouched, so the mod gives each of them the master's own Compressor and
 * Peak Limiter (qsa.c). In the game each bus reached those effects only after
 * its own bus volume and its parents', which Wwise applies after a bus's
 * effects. Measured in the game (2026-12-16), a copy at the master's
 * thresholds on a bus with +6 dB after it came out at +5 dBFS instead of
 * -1. So each bus gets the master's settings with both thresholds moved by
 * the gain that still follows it, read from Init.bnk:
 *   +6 dB  3139267541 (its own bus volume) and the three buses under
 *          1557941045 (+6 dB there): compressor -26 dB, limiter -7 dB
 *   -1 dB  2139031715 (its own bus volume): compressor -19 dB, limiter 0 dB
 *    0 dB  the rest: the master's own -20 dB and -1 dB
 * States can add up to 3 dB more on 247557814, above the three buses under
 * it; the offsets use the gain with no state set. Moving the +6 dB in front
 * of the effects instead (into the voice volume) was rejected: a meter on
 * 3135053494, under 3139267541, drives the game's ducking of the scene
 * effects and would then read 6 dB hotter.
 *
 * HOW. SetBusEffect takes only an effect shareset that a loaded bank holds,
 * so the four settings are added to Init.bnk as the game loads it (by name,
 * through the LoadBank hook of dialogue.c): each a copy of the master's
 * shareset with a new id and its threshold changed. Nothing the game has is
 * altered, and nothing on disk. The bank must be the one this mod knows: its
 * id, and both master sharesets byte for byte (size and FNV-1a), and the new
 * ids must be free; otherwise the game loads its own bank, the log says why,
 * and the buses get the master's own settings. Init is loaded only once
 * spatial sound has been decided (waiting up to 5 s for it); without spatial
 * sound the game's own load runs untouched. */

#define MIX_COMP_SRC_HASH 652733631u    /* FNV-1a of the master compressor's 41-byte item */
#define MIX_LIM_SRC_HASH  1023405808u   /* FNV-1a of the master limiter's 41-byte item */
#define MIX_SRC_SIZE      41u
#define MIX_THRESHOLD_AT  12u           /* id, plugin id, param size, then the threshold */

static const struct { uint32_t id, src; float threshold; } k_mix_new[4] = {
    { FOLD_COMP_PLUS6, MASTER_COMPRESSOR_FX, -26.0f },
    { FOLD_LIM_PLUS6, MASTER_LIMITER_FX, -7.0f },
    { FOLD_COMP_MINUS1, MASTER_COMPRESSOR_FX, -19.0f },
    { FOLD_LIM_MINUS1, MASTER_LIMITER_FX, 0.0f },
};

static volatile LONG g_mix_want;   /* 0 not decided yet, 1 spatial sound planned, -1 not */


/* The whole Init bank -> a copy with the four sharesets appended to HIRC. */
static BOOL mix_rebuild(const BYTE *in, size_t n, BYTE **out, size_t *out_n, char *why, size_t whyn)
{
    const BYTE *src[2] = { NULL, NULL };
    BOOL clash = FALSE;
    size_t o = 0, hirc = 0;
    while (o < n) {
        uint32_t sz;
        memcpy(&sz, in + o + 4, 4);
        if (!memcmp(in + o, "HIRC", 4)) {
            uint32_t cnt;
            memcpy(&cnt, in + o + 8, 4);
            size_t p = o + 12;
            hirc = o;
            for (uint32_t i = 0; i < cnt; i++) {
                uint32_t isz, id = 0;
                memcpy(&isz, in + p + 1, 4);
                if (isz >= 4) memcpy(&id, in + p + 5, 4);
                for (int k = 0; k < 4; k++) clash |= id == k_mix_new[k].id;
                if (in[p] == 0x10 && isz == MIX_SRC_SIZE) {
                    uint32_t h = dlg_fnv1a(in + p + 5, isz);
                    if (id == MASTER_COMPRESSOR_FX && h == MIX_COMP_SRC_HASH) src[0] = in + p;
                    if (id == MASTER_LIMITER_FX && h == MIX_LIM_SRC_HASH) src[1] = in + p;
                }
                p += 5 + isz;
            }
        }
        o += 8 + sz;
    }
    if (!src[0] || !src[1]) { snprintf(why, whyn, "the master's compressor or limiter is not the one this mod knows"); return FALSE; }
    if (clash) { snprintf(why, whyn, "the bank already holds an id the mod would add"); return FALSE; }
    size_t add = 4 * (5 + MIX_SRC_SIZE);
    BYTE *b = VirtualAlloc(NULL, n + add, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!b) { snprintf(why, whyn, "out of memory"); return FALSE; }
    uint32_t hsz, cnt;
    memcpy(&hsz, in + hirc + 4, 4);
    memcpy(&cnt, in + hirc + 8, 4);
    size_t hend = hirc + 8 + hsz;
    memcpy(b, in, hend);
    for (int k = 0; k < 4; k++) {
        BYTE *it = b + hend + (size_t)k * (5 + MIX_SRC_SIZE);
        memcpy(it, src[k_mix_new[k].src == MASTER_LIMITER_FX], 5 + MIX_SRC_SIZE);
        memcpy(it + 5, &k_mix_new[k].id, 4);
        memcpy(it + 5 + MIX_THRESHOLD_AT, &k_mix_new[k].threshold, 4);
    }
    memcpy(b + hend + add, in + hend, n - hend);
    hsz += (uint32_t)add;
    cnt += 4;
    memcpy(b + hirc + 4, &hsz, 4);
    memcpy(b + hirc + 8, &cnt, 4);
    if (!dlg_bank_ok(b, n + add, NULL)) {
        VirtualFree(b, 0, MEM_RELEASE);
        snprintf(why, whyn, "the rebuilt bank failed its own check");
        return FALSE;
    }
    *out = b;
    *out_n = n + add;
    return TRUE;
}

/* TRUE when it loaded the Init bank itself; *ret is the result for the game.
 * FALSE: the caller runs the game's own LoadBank. */
static BOOL mix_try_load(const char *name, uint32_t *out_id, int *ret)
{
    if (_stricmp(name, "Init") && _stricmp(name, "Init.bnk")) return FALSE;
    for (int i = 0; i < 500 && !g_mix_want; i++) Sleep(10);
    if (g_mix_want != 1) return FALSE;
    char why[128] = "";
    size_t n = 0, pn = 0;
    BYTE *bank = dlg_read_bank(L"Init.bnk", &n, why, sizeof why), *patched = NULL;
    uint32_t id = 0;
    BOOL ok = bank != NULL;
    if (ok && !(dlg_bank_ok(bank, n, &id) && id == dlg_hash("Init"))) {
        ok = FALSE;
        snprintf(why, sizeof why, "the file read is not the game's Init bank");
    }
    if (ok) ok = mix_rebuild(bank, n, &patched, &pn, why, sizeof why);
    if (bank) VirtualFree(bank, 0, MEM_RELEASE);
    pfn_lb_copy copy = (pfn_lb_copy)(void *)GetProcAddress(g_game, "?LoadBankMemoryCopy@SoundEngine@AK@@YA?AW4AKRESULT@@PEBXIAEAI@Z");
    if (ok && !copy) { ok = FALSE; snprintf(why, sizeof why, "Wwise's LoadBankMemoryCopy was not found"); }
    int r = 0;
    if (ok) {
        uint32_t got_id = 0;
        r = copy(patched, (uint32_t)pn, &got_id);
        if (r != 1) { ok = FALSE; snprintf(why, sizeof why, "Wwise refused the changed bank (result %d)", r); }
        else if (out_id) *out_id = got_id;
    }
    if (patched) VirtualFree(patched, 0, MEM_RELEASE);
    if (!ok) {
        qlog("Per-bus compressor and limiter settings NOT added: %s. The buses get the master's own settings.", why);
        return FALSE;
    }
    InterlockedExchange(&g_mix_ok, 1);
    qlog("Added the per-bus compressor and limiter settings to the game's Init bank.");
    *ret = r;
    return TRUE;
}
