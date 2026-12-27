#include "client_update.h"
#include "client_update_internal.h"
#include "diagnostics.h"
#include "elf_layout.h"
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <switch.h>

static UpdateJob job;
static const char *failure;
uint64_t updateNow(void) { return armTicksToNs(armGetSystemTick()) / 1000000ull; }
bool updateCancelled(const UpdateJob *state) {
    return atomic_load(&state->cancel) || (atomic_load(&state->phase) == UPDATE_CHECK && updateNow() >= atomic_load(&state->check_deadline));
}
void updateProgress(UpdateJob *state, UpdatePhase phase, unsigned progress) {
    atomic_store(&state->progress, progress);
    atomic_store(&state->phase, phase);
}
static bool installedClient(uint32_t revision) {
    struct stat info;
    ElfLayout layout;
    return revision && !stat(UPDATE_GAME "/" UPDATE_RESOURCES, &info) && S_ISREG(info.st_mode) && info.st_size > 0 &&
           elfReadLayout(UPDATE_GAME "/" UPDATE_BINARY, &layout, false);
}

static UpdateHttp *checkRevision(UpdateJob *state, UpdateRemote *remote) {
    if (!state->network_ready) return NULL;
    // The Wi-Fi connection may not be up yet after waking the console.
    for (unsigned attempt = 1; attempt <= 2 && !atomic_load(&state->cancel); ++attempt) {
        atomic_store(&state->check_deadline, updateNow() + 6000);
        updateProgress(state, UPDATE_CHECK, 0);
        UpdateHttp *http = NULL;
        while (!updateCancelled(state) && !(http = updateHttpOpen(state))) svcSleepThread(250000000);
        if (http && updateRemoteRevision(http, remote) && !updateCancelled(state)) return http;
        diagnosticsTrace("update.check=FAILED attempt=%u http=%d timeout=%d", attempt, http != NULL, updateCancelled(state));
        updateHttpClose(http);
    }
    return NULL;
}

static UpdatePhase installClient(UpdateJob *state, UpdateHttp *http, const UpdateRemote *remote) {
    updateProgress(state, UPDATE_DOWNLOAD, 0);
    // Reclaim any interrupted download before checking free space. Recovery has already run.
    if (!updateClean() || !updateMakeParents(UPDATE_ARCHIVE) || !updateMakeParents(UPDATE_GAME "/roms/") || !updateMakeParents(UPDATE_GAME "/log/") ||
        !updateMakeParents(UPDATE_GAME "/data/mods/") || !updateMakeParents(UPDATE_GAME "/data/zones/"))
        return UPDATE_FAILED;
    struct statvfs storage;
    uint64_t needed = remote->bytes + remote->expanded + 16 * 1024 * 1024;
    if (statvfs(UPDATE_ROOT, &storage) || !storage.f_frsize) return UPDATE_FAILED;
    if (needed / storage.f_frsize + (needed % storage.f_frsize != 0) > storage.f_bavail) return UPDATE_NO_SPACE;

    UpdateEntry *entries = NULL;
    unsigned count = 0;
    bool ok = updateHttpDownload(http, remote) && updatePrepare(state, remote->revision, &entries, &count) && updateInstall(state, entries, count);
    free(entries);
    if (!ok) {
        diagnosticsTrace("update.failed phase=%u progress=%u", atomic_load(&state->phase), atomic_load(&state->progress));
        if (!updateRecover(state)) return UPDATE_BROKEN;
        updateClean();
        return UPDATE_FAILED;
    }
    diagnosticsTrace("update.installed revision=%u", remote->revision);
    return UPDATE_DONE;
}

static void worker(void *argument) {
    UpdateJob *state = argument;
    UpdatePhase result = UPDATE_BROKEN;
    if (updateRecover(state)) {
        uint32_t revision = updateInstalledRevision(UPDATE_GAME "/revision.txt");
        state->installed = installedClient(revision);
        diagnosticsTrace("update.local revision=%u ready=%d", revision, state->installed);
        UpdateRemote remote = {0};
        UpdateHttp *http = checkRevision(state, &remote);
        if (!http) {
            result = UPDATE_CHECK_FAILED;
        } else {
            diagnosticsTrace("update.remote revision=%u", remote.revision);
            result = state->installed && revision >= remote.revision ? UPDATE_DONE : installClient(state, http, &remote);
            updateHttpClose(http);
        }
    }
    updateProgress(state, result, result == UPDATE_DONE ? 1000 : 0);
    atomic_store(&state->finished, true);
}

static const char *statusMessage(unsigned phase) {
    switch (phase) {
        case UPDATE_RECOVER: return "Checking the previous installation...";
        case UPDATE_CHECK: return "Checking for PokeMMO updates...";
        case UPDATE_DOWNLOAD: return "Downloading PokeMMO...";
        case UPDATE_EXTRACT: return "Extracting PokeMMO...";
        case UPDATE_INSTALL: return "Installing PokeMMO...";
        default: return NULL;
    }
}
static const char *errorMessage(unsigned phase) {
    switch (phase) {
        case UPDATE_CHECK_FAILED:
            return job.installed ? "Couldn't check for updates. Check your connection." : "PokeMMO needs an internet connection to install.";
        case UPDATE_NO_SPACE: return "Not enough space on the SD card to install PokeMMO.";
        case UPDATE_BROKEN: return "Couldn't restore the interrupted installation. Check your SD card.";
        default: return "Couldn't install PokeMMO. Check your connection and SD card.";
    }
}

static bool runAttempt(void) {
    atomic_store(&job.cancel, false);
    atomic_store(&job.finished, false);
    atomic_store(&job.phase, UPDATE_RECOVER);
    atomic_store(&job.progress, 0);
    atomic_store(&job.resolver, 0);
    job.installed = false;
    Thread thread;
    Result rc = threadCreate(&thread, worker, &job, NULL, 256 * 1024, 0x3b, -2);
    if (R_SUCCEEDED(rc)) {
        rc = threadStart(&thread);
        if (R_FAILED(rc)) threadClose(&thread);
    }
    if (R_FAILED(rc)) {
        failure = "Couldn't start the PokeMMO installer. Restart the application.";
        return false;
    }
    uint64_t begin = updateNow(), drawn_at = 0;
    while (!atomic_load(&job.finished)) {
        if (!appletMainLoop()) atomic_store(&job.cancel, true);
        unsigned phase = atomic_load(&job.phase);
        if (updateCancelled(&job)) {
            u32 handle = atomic_exchange(&job.resolver, 0);
            if (handle) resolverCancel(handle);
        }
        const char *message = statusMessage(phase);
        uint64_t now = updateNow();
        bool checking = phase == UPDATE_CHECK || phase == UPDATE_RECOVER;
        if (!atomic_load(&job.cancel) && message && (!checking || now - begin >= 1000) && now - drawn_at >= 100) {
            if (updateScreenOpen()) updateScreenDraw(atomic_load(&job.progress), message, checking ? "Please wait." : NULL);
            drawn_at = now;
        }
        svcSleepThread(10000000);
    }
    threadWaitForExit(&thread);
    threadClose(&thread);
    return !atomic_load(&job.cancel);
}

const char *clientUpdateFailure(void) { return failure ? failure : ""; }
bool clientUpdateBeforeLaunch(bool network_ready) {
    failure = NULL;
    job.network_ready = network_ready;
    bool launch = false, update_required = false;
    while (runAttempt()) {
        unsigned phase = atomic_load(&job.phase);
        if (phase == UPDATE_DONE) {
            launch = true;
            break;
        }
        diagnosticsTrace("update.error phase=%u", phase);
        if (!updateScreenOpen()) {
            failure = errorMessage(phase);
            break;
        }
        // Never start a missing, incomplete or known outdated client. A failed check needs an explicit choice.
        if (phase != UPDATE_CHECK_FAILED) update_required = true;
        bool can_skip = phase == UPDATE_CHECK_FAILED && job.installed && !update_required;
        padConfigureInput(1, HidNpadStyleSet_NpadStandard);
        PadState pad;
        padInitializeDefault(&pad);
        updateScreenDraw(0, errorMessage(phase), can_skip ? "A: Retry     X: Start installed client     +: Quit" : "A: Retry     +: Quit");
        bool retry = false;
        while (appletMainLoop()) {
            padUpdate(&pad);
            u64 down = padGetButtonsDown(&pad);
            if (down & HidNpadButton_Plus) break;
            if (down & HidNpadButton_A) {
                retry = true;
                break;
            }
            if (can_skip && (down & HidNpadButton_X)) {
                launch = true;
                break;
            }
            svcSleepThread(16000000);
        }
        if (!retry) break;
        updateScreenClose();
    }
    updateScreenClose();
    return launch;
}
