// ShaderLoaderMod - carrega .material.bin de uma pasta externa no Minecraft Bedrock (Android)
// Ideia (a mesma do MB Loader): quando o jogo pede
//   renderer/materials/XXX.material.bin  ao AAssetManager (dentro do APK),
// devolvemos o arquivo equivalente da pasta de shaders do usuario.
//
// Pasta lida: <Android/data/PACOTE/files/shaders/>  ex.:
//   /storage/emulated/0/Android/data/com.mojang.minecraftpe/files/shaders/RenderChunk.material.bin
//
// NAO TESTADO em aparelho. Veja o README.

#include <android/asset_manager.h>
#include <android/log.h>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <pthread.h>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_set>

extern "C" {
#include "xhook.h"
}

#define TAG "ShaderLoaderMod"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, TAG, __VA_ARGS__)

struct FakeAsset {
    int fd;
    off64_t size;
    off64_t pos;
    void* map;
};

static std::mutex g_mu;
static std::unordered_set<void*> g_fakes;
static std::string g_dir;

static bool isFake(const void* p) {
    std::lock_guard<std::mutex> l(g_mu);
    return g_fakes.count(const_cast<void*>(p)) > 0;
}

static std::string packageName() {
    char buf[256] = {0};
    int fd = open("/proc/self/cmdline", O_RDONLY);
    if (fd < 0) return "com.mojang.minecraftpe";
    read(fd, buf, sizeof(buf) - 1);
    close(fd);
    return buf;
}

// ---------- originais ----------
static AAsset* (*o_open)(AAssetManager*, const char*, int);
static int (*o_read)(AAsset*, void*, size_t);
static off_t (*o_seek)(AAsset*, off_t, int);
static off64_t (*o_seek64)(AAsset*, off64_t, int);
static off_t (*o_len)(AAsset*);
static off64_t (*o_len64)(AAsset*);
static off_t (*o_rem)(AAsset*);
static off64_t (*o_rem64)(AAsset*);
static const void* (*o_buf)(AAsset*);
static void (*o_close)(AAsset*);
static int (*o_alloc)(AAsset*);
static int (*o_fd)(AAsset*, off_t*, off_t*);

// ---------- hooks ----------
static AAsset* h_open(AAssetManager* m, const char* name, int mode) {
    static const char* prefix = "renderer/materials/";
    static const char* suffix = ".material.bin";
    if (name && !g_dir.empty() && strncmp(name, prefix, strlen(prefix)) == 0) {
        size_t n = strlen(name), s = strlen(suffix);
        if (n > s && strcmp(name + n - s, suffix) == 0) {
            std::string path = g_dir + (name + strlen(prefix));
            int fd = open(path.c_str(), O_RDONLY);
            if (fd >= 0) {
                struct stat st;
                if (fstat(fd, &st) == 0 && st.st_size > 0) {
                    auto* fa = new FakeAsset{fd, st.st_size, 0, nullptr};
                    { std::lock_guard<std::mutex> l(g_mu); g_fakes.insert(fa); }
                    LOGI("shader carregado: %s", path.c_str());
                    return reinterpret_cast<AAsset*>(fa);
                }
                close(fd);
            }
        }
    }
    return o_open(m, name, mode);
}

static int h_read(AAsset* a, void* buf, size_t cnt) {
    if (!isFake(a)) return o_read(a, buf, cnt);
    auto* f = (FakeAsset*)a;
    ssize_t r = pread64(f->fd, buf, cnt, f->pos);
    if (r < 0) return -1;
    f->pos += r;
    return (int)r;
}

static off64_t doSeek(FakeAsset* f, off64_t off, int whence) {
    off64_t np = whence == SEEK_SET ? off : whence == SEEK_CUR ? f->pos + off : f->size + off;
    if (np < 0 || np > f->size) return -1;
    f->pos = np;
    return np;
}
static off_t h_seek(AAsset* a, off_t off, int w) { return isFake(a) ? (off_t)doSeek((FakeAsset*)a, off, w) : o_seek(a, off, w); }
static off64_t h_seek64(AAsset* a, off64_t off, int w) { return isFake(a) ? doSeek((FakeAsset*)a, off, w) : o_seek64(a, off, w); }
static off_t h_len(AAsset* a) { return isFake(a) ? (off_t)((FakeAsset*)a)->size : o_len(a); }
static off64_t h_len64(AAsset* a) { return isFake(a) ? ((FakeAsset*)a)->size : o_len64(a); }
static off_t h_rem(AAsset* a) { return isFake(a) ? (off_t)(((FakeAsset*)a)->size - ((FakeAsset*)a)->pos) : o_rem(a); }
static off64_t h_rem64(AAsset* a) { return isFake(a) ? (((FakeAsset*)a)->size - ((FakeAsset*)a)->pos) : o_rem64(a); }
static int h_alloc(AAsset* a) { return isFake(a) ? 0 : o_alloc(a); }

static const void* h_buf(AAsset* a) {
    if (!isFake(a)) return o_buf(a);
    auto* f = (FakeAsset*)a;
    if (!f->map) {
        void* m = mmap(nullptr, f->size, PROT_READ, MAP_PRIVATE, f->fd, 0);
        if (m == MAP_FAILED) return nullptr;
        f->map = m;
    }
    return f->map;
}

static int h_fd(AAsset* a, off_t* start, off_t* len) {
    if (!isFake(a)) return o_fd(a, start, len);
    auto* f = (FakeAsset*)a;
    *start = 0;
    *len = (off_t)f->size;
    return dup(f->fd);
}

static void h_close(AAsset* a) {
    if (!isFake(a)) { o_close(a); return; }
    auto* f = (FakeAsset*)a;
    { std::lock_guard<std::mutex> l(g_mu); g_fakes.erase(f); }
    if (f->map) munmap(f->map, f->size);
    close(f->fd);
    delete f;
}

// ---------- instalacao ----------
#define REG(sym, hook, orig) \
    xhook_register(".*libminecraftpe\\.so$", sym, (void*)hook, (void**)&orig)

static void installHooks() {
    REG("AAssetManager_open", h_open, o_open);
    REG("AAsset_read", h_read, o_read);
    REG("AAsset_seek", h_seek, o_seek);
    REG("AAsset_seek64", h_seek64, o_seek64);
    REG("AAsset_getLength", h_len, o_len);
    REG("AAsset_getLength64", h_len64, o_len64);
    REG("AAsset_getRemainingLength", h_rem, o_rem);
    REG("AAsset_getRemainingLength64", h_rem64, o_rem64);
    REG("AAsset_getBuffer", h_buf, o_buf);
    REG("AAsset_isAllocated", h_alloc, o_alloc);
    REG("AAsset_openFileDescriptor", h_fd, o_fd);
    REG("AAsset_close", h_close, o_close);
    xhook_refresh(0);
}

static void* worker(void*) {
    // o libminecraftpe.so pode ainda nao estar carregado: tenta algumas vezes
    for (int i = 0; i < 20; i++) {
        installHooks();
        usleep(500 * 1000);
    }
    return nullptr;
}

__attribute__((constructor)) static void init() {
    g_dir = "/storage/emulated/0/Android/data/" + packageName() + "/files/shaders/";
    mkdir(g_dir.c_str(), 0775);
    LOGI("pasta de shaders: %s", g_dir.c_str());
    pthread_t t;
    pthread_create(&t, nullptr, worker, nullptr);
    pthread_detach(t);
}
