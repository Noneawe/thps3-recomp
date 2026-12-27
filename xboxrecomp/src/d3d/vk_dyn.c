/*
 * vk_dyn.c - the Vulkan loader the runtime calls on Android, Windows and
 * Linux, opened at run time. See vk_dyn.h.
 *
 * Windows: vulkan-1.dll. Linux: libvulkan.so.1, then libvulkan.so. When
 * neither opens, every call fails the way a loader with no driver does
 * (VK_ERROR_INITIALIZATION_FAILED, no instance) and xr_vk_loader_error()
 * says why, for the message the player sees (nv2a_vk_core.c, the presenter).
 *
 * Android: the system's loader, or a replacement driver opened through
 * libadrenotools (android_host.h has the variables; the activity sets them):
 *   RECOMP_ANDROID_DRIVER_DIR   a directory in the app's own internal storage
 *                               or its native library directory (the dynamic
 *                               linker refuses anything on shared storage)
 *   RECOMP_ANDROID_DRIVER_NAME  the driver's file name there, e.g.
 *                               libvulkan_freedreno.so (Mesa Turnip)
 *   RECOMP_ANDROID_LIB_DIR      the app's native library directory, where
 *                               libadrenotools' hook libraries are
 * libadrenotools (github.com/bylaws/libadrenotools, BSD-2-Clause) opens a
 * private copy of the system's libvulkan.so whose driver lookup ends at that
 * file; no root, nothing outside the app. Without the variables, or built
 * without libadrenotools, the loader is the system's.
 */
#include "vk_dyn.h"

#if defined(XR_VK_DYNAMIC)

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include "../platform/xr_log.h"   /* the print gate (also force-included) */
#if defined(_WIN32)
#include <windows.h>
#else
#include <dlfcn.h>
#endif
#if defined(__ANDROID__)
#include <SDL.h>
#include <SDL_system.h>
#if defined(XBOXRECOMP_HAVE_ADRENOTOOLS)
#include <adrenotools/driver.h>
#endif
#endif

/* Seen by the loader's users and, on Android, by SDL's dlsym. */
#if defined(_WIN32)
#define XR_VK_EXPORT
#else
#define XR_VK_EXPORT __attribute__((visibility("default")))
#endif

static pthread_once_t s_once = PTHREAD_ONCE_INIT;
static PFN_vkGetInstanceProcAddr s_gipa;
#if defined(__ANDROID__)
static char s_driver[256] = "system";
static int s_failed;
#endif
static char s_loader_err[256];

#if defined(__ANDROID__)
/* TU_DEBUG defaults, asked before the driver is opened; a TU_DEBUG the player
 * set (env.txt, even empty) is left as it is.
 *
 * The Turnip in the app (opened from the native library directory) is, since
 * BO-152, a prebuilt Mesa 26.2.0-devel build (whitebelyash's, as
 * UnleashedRecomp-Android ships it for its "A725 Performance" setting; see
 * docs/android.md). It runs with TU_DEBUG=sysmem,nobin on every Adreno, as
 * that app runs it: on the Retroid Pocket 5's Adreno 650 that pair ran with no
 * GPU hang where Mesa 26.2.4 hung every few minutes in races.
 *
 * BO-128: for a driver of the player's choosing on an Adreno 6xx, Turnip's
 * GMEM rendering with hardware binning wedges the GPU now and then
 * (RBBM_STATUS 0x00E59005, the vertex front end and the shader cores busy with
 * no memory traffic; the family of Mesa issues #5220 and #4923), so there the
 * old default stays: no binning pass and no UBWC (nobin,noubwc). */
static void turnip_defaults(int bundled)
{
    char model[64] = "";
    FILE *f;
    if (getenv("TU_DEBUG"))
        return;
    f = fopen("/sys/class/kgsl/kgsl-3d0/gpu_model", "r");
    if (f) {
        if (!fgets(model, sizeof model, f))
            model[0] = 0;
        fclose(f);
    }
    model[strcspn(model, "\r\n")] = 0;
    if (bundled) {
        setenv("TU_DEBUG", "sysmem,nobin", 0);
        fprintf(stderr, "[vulkan] %s, the Turnip in the app: TU_DEBUG=sysmem,nobin\n",
                model[0] ? model : "GPU");
        return;
    }
    if (strncmp(model, "Adreno6", 7))
        return;
    setenv("TU_DEBUG", "nobin,noubwc", 0);
    fprintf(stderr, "[vulkan] %s: TU_DEBUG=nobin,noubwc (no binning pass, no UBWC)\n", model);
}

/* The driver in the app: the one in the native library directory. */
static int same_dir(const char *a, const char *b)
{
    size_t na, nb;
    if (!a || !b)
        return 0;
    na = strlen(a);
    nb = strlen(b);
    while (na > 1 && a[na - 1] == '/')
        na--;
    while (nb > 1 && b[nb - 1] == '/')
        nb--;
    return na == nb && !strncmp(a, b, na);
}

#endif /* __ANDROID__ */

#if defined(__ANDROID__)
static void open_loader(void)
{
    void *h = NULL;
    const char *dir = getenv("RECOMP_ANDROID_DRIVER_DIR");
    const char *name = getenv("RECOMP_ANDROID_DRIVER_NAME");
    const char *lib = getenv("RECOMP_ANDROID_LIB_DIR");

    if (dir && *dir && name && *name && strcmp(name, "system")) {
#if defined(XBOXRECOMP_HAVE_ADRENOTOOLS)
        char d[1024];
        turnip_defaults(same_dir(dir, lib));
        size_t n = strlen(dir);
        /* libadrenotools joins directory and name as they are. */
        snprintf(d, sizeof d, "%s%s", dir, n && dir[n - 1] == '/' ? "" : "/");
        if (lib && *lib)
            h = adrenotools_open_libvulkan(RTLD_NOW, ADRENOTOOLS_DRIVER_CUSTOM, NULL, lib,
                                           d, name, NULL, NULL);
        if (h) {
            snprintf(s_driver, sizeof s_driver, "%s", name);
            fprintf(stderr, "[vulkan] replacement driver %s%s opened through libadrenotools\n",
                    d, name);
        } else {
            /* A driver of the player's choosing that cannot be opened: the
             * one the app came with (RECOMP_ANDROID_DRIVER_FALLBACK_DIR and
             * _NAME, set by the activity for a chosen package), at this
             * start, and said on the screen. */
            const char *fdir = getenv("RECOMP_ANDROID_DRIVER_FALLBACK_DIR");
            const char *fname = getenv("RECOMP_ANDROID_DRIVER_FALLBACK_NAME");
            s_failed = 1;
            XR_ERROR( "[vulkan] replacement driver %s%s could not be opened through"
                    " libadrenotools (hooks in %s)\n",
                    d, name, lib && *lib ? lib : "(RECOMP_ANDROID_LIB_DIR not set)");
            if (fdir && *fdir && fname && *fname && lib && *lib) {
                char fd[1024];
                size_t fn = strlen(fdir);
                snprintf(fd, sizeof fd, "%s%s", fdir, fn && fdir[fn - 1] == '/' ? "" : "/");
                h = adrenotools_open_libvulkan(RTLD_NOW, ADRENOTOOLS_DRIVER_CUSTOM, NULL, lib,
                                               fd, fname, NULL, NULL);
                if (h) {
                    char msg[320];
                    s_failed = 0;
                    snprintf(s_driver, sizeof s_driver, "%s", fname);
                    snprintf(msg, sizeof msg, "The chosen graphics driver (%s) could not be"
                             " opened; the driver in the app is used.", name);
                    fprintf(stderr, "[vulkan] %s (%s%s)\n", msg, fd, fname);
                    SDL_AndroidShowToast(msg, 1, -1, 0, 0);
                }
            }
            if (!h)
                fprintf(stderr, "[vulkan] the system driver instead\n");
        }
#else
        s_failed = 1;
        fprintf(stderr, "[vulkan] RECOMP_ANDROID_DRIVER_NAME=%s: this build has no"
                " libadrenotools; the system driver instead\n", name);
#endif
    }
    if (!h)
        h = dlopen("libvulkan.so", RTLD_NOW | RTLD_LOCAL);
    if (h)
        s_gipa = (PFN_vkGetInstanceProcAddr)dlsym(h, "vkGetInstanceProcAddr");
    if (!s_gipa) {
        const char *e = dlerror();
        snprintf(s_loader_err, sizeof s_loader_err, "libvulkan.so could not be opened%s%s",
                 e ? ": " : "", e ? e : "");
        XR_ERROR( "[vulkan] no Vulkan loader: %s\n", e ? e : "(no reason given)");
    }
}

#elif defined(_WIN32)

static void open_loader(void)
{
    const char *ovr = getenv("RECOMP_VULKAN_LOADER");
    const char *name = ovr && *ovr ? ovr : "vulkan-1.dll";
    HMODULE h = LoadLibraryA(name);

    if (!h) {
        snprintf(s_loader_err, sizeof s_loader_err,
                 "%s could not be loaded (Windows error %lu): no Vulkan graphics driver"
                 " is installed", name, (unsigned long)GetLastError());
    } else {
        s_gipa = (PFN_vkGetInstanceProcAddr)(void (*)(void))GetProcAddress(h, "vkGetInstanceProcAddr");
        if (!s_gipa)
            snprintf(s_loader_err, sizeof s_loader_err,
                     "vulkan-1.dll has no vkGetInstanceProcAddr: it is not a Vulkan loader");
    }
    if (!s_gipa)
        XR_ERROR( "[vulkan] no Vulkan loader: %s\n", s_loader_err);
}

#else /* Linux */

static void open_loader(void)
{
    /* The versioned name first: a bare libvulkan.so is the development
     * package's symlink, which most players do not have. RTLD_GLOBAL is not
     * asked for; SDL opens the same file by its own call and gets this copy.
     * RECOMP_VULKAN_LOADER=<file> opens that file instead (tests, a driver
     * under development). */
#if defined(__APPLE__)
    static const char *const names[] = { "libvulkan.1.dylib", "libvulkan.dylib",
                                         "/opt/homebrew/lib/libvulkan.1.dylib" };
#else
    static const char *const names[] = { "libvulkan.so.1", "libvulkan.so" };
#endif
    const char *ovr = getenv("RECOMP_VULKAN_LOADER");
    void *h = NULL;
    const char *e = NULL;
    size_t i;

    if (ovr && *ovr) {
        h = dlopen(ovr, RTLD_NOW | RTLD_LOCAL);
        if (!h)
            e = dlerror();
    } else {
        for (i = 0; !h && i < sizeof names / sizeof names[0]; i++) {
            h = dlopen(names[i], RTLD_NOW | RTLD_LOCAL);
            if (!h && !e)
                e = dlerror();
        }
    }
    if (h)
        s_gipa = (PFN_vkGetInstanceProcAddr)dlsym(h, "vkGetInstanceProcAddr");
    if (h && !s_gipa)
        e = "it has no vkGetInstanceProcAddr";
    if (!s_gipa) {
        snprintf(s_loader_err, sizeof s_loader_err,
                 "%s could not be opened: no Vulkan loader is installed%s%s",
                 ovr && *ovr ? ovr : names[0], e ? " (" : "", e ? e : "");
        if (e && strlen(s_loader_err) + 2 < sizeof s_loader_err)
            strcat(s_loader_err, ")");
        XR_ERROR( "[vulkan] no Vulkan loader: %s\n", s_loader_err);
    }
}

#endif

int xr_vk_loader_ok(void)
{
    pthread_once(&s_once, open_loader);
    return s_gipa != NULL;
}

const char *xr_vk_loader_error(void)
{
    pthread_once(&s_once, open_loader);
    return s_gipa ? "" : s_loader_err;
}

#if defined(__ANDROID__)
const char *xr_android_vk_driver(void)
{
    pthread_once(&s_once, open_loader);
    return s_driver;
}

int xr_android_vk_driver_failed(void)
{
    pthread_once(&s_once, open_loader);
    return s_failed;
}
#endif

XR_VK_EXPORT
VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance,
                                                               const char *name)
{
    pthread_once(&s_once, open_loader);
    return s_gipa ? s_gipa(instance, name) : NULL;
}

/* The four commands that exist before an instance does start as these: they
 * open the loader and go on to its own. vkCreateInstance then fills in every
 * other pointer from the new instance (one instance and one device in this
 * runtime, so the instance-level entry points serve the device too). A
 * second instance (the bug report's probe) fills them with the same loader
 * functions again. */
static VKAPI_ATTR VkResult VKAPI_CALL boot_vkEnumerateInstanceVersion(uint32_t *version)
{
    PFN_vkEnumerateInstanceVersion f = (PFN_vkEnumerateInstanceVersion)
        vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceVersion");
    if (!f) {               /* a Vulkan 1.0 loader has none */
        *version = VK_API_VERSION_1_0;
        return s_gipa ? VK_SUCCESS : VK_ERROR_INITIALIZATION_FAILED;
    }
    return f(version);
}

static VKAPI_ATTR VkResult VKAPI_CALL boot_vkEnumerateInstanceExtensionProperties(
    const char *layer, uint32_t *count, VkExtensionProperties *props)
{
    PFN_vkEnumerateInstanceExtensionProperties f = (PFN_vkEnumerateInstanceExtensionProperties)
        vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceExtensionProperties");
    if (!f) {
        *count = 0;
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    return f(layer, count, props);
}

static VKAPI_ATTR VkResult VKAPI_CALL boot_vkEnumerateInstanceLayerProperties(
    uint32_t *count, VkLayerProperties *props)
{
    PFN_vkEnumerateInstanceLayerProperties f = (PFN_vkEnumerateInstanceLayerProperties)
        vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkEnumerateInstanceLayerProperties");
    if (!f) {
        *count = 0;
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    return f(count, props);
}

/* vkCreateDevice as the loader has it, and the one the runtime calls: after
 * it, any command the instance did not hand out (an old loader does not know
 * the Vulkan 1.3 names, but the driver's device does) is asked of the device. */
static PFN_vkCreateDevice s_real_create_device;

static VKAPI_ATTR VkResult VKAPI_CALL boot_vkCreateDevice(
    VkPhysicalDevice phys, const VkDeviceCreateInfo *ci, const VkAllocationCallbacks *alloc,
    VkDevice *device)
{
    VkResult r = s_real_create_device ? s_real_create_device(phys, ci, alloc, device)
                                      : VK_ERROR_INITIALIZATION_FAILED;
    if (r != VK_SUCCESS || !xr_vkGetDeviceProcAddr)
        return r;
    /* Every device-level command from the device itself (BO-282.7, G1):
     * what the instance handed out for them are the loader's trampolines,
     * which look the device's dispatch table up again at every call. WPR on
     * Windows (AMD, the driver store's loader, RTSS/OBS/Sunshine implicit
     * layers present) put that at ~0.33 ms of the render thread a picture.
     * The device answers NULL for instance-level names, which keep theirs. */
#define XR_VK_FILL(name) \
    { \
        PFN_vkVoidFunction p_ = xr_vkGetDeviceProcAddr(*device, #name); \
        if (p_) \
            xr_##name = (PFN_##name)p_; \
    }
    XR_VK_FUNCS(XR_VK_FILL)
#undef XR_VK_FILL
    if (!xr_vkCmdBeginRenderingKHR) xr_vkCmdBeginRenderingKHR = xr_vkCmdBeginRendering;
    if (!xr_vkCmdEndRenderingKHR)   xr_vkCmdEndRenderingKHR = xr_vkCmdEndRendering;
    if (!xr_vkCmdBeginRendering)    xr_vkCmdBeginRendering = xr_vkCmdBeginRenderingKHR;
    if (!xr_vkCmdEndRendering)      xr_vkCmdEndRendering = xr_vkCmdEndRenderingKHR;
    return r;
}

const char *xr_vk_missing_core13(void)
{
    static const struct { const char *name; const void *const *ptr; } need[] = {
#define XR_VK_NEED(n) { #n, (const void *const *)&xr_##n },
        XR_VK_NEED(vkGetPhysicalDeviceFeatures2)
        XR_VK_NEED(vkGetPhysicalDeviceProperties2)
        XR_VK_NEED(vkCmdBeginRendering)
        XR_VK_NEED(vkCmdEndRendering)
        XR_VK_NEED(vkCmdPipelineBarrier2)
        XR_VK_NEED(vkGetSemaphoreCounterValue)
        XR_VK_NEED(vkWaitSemaphores)
        XR_VK_NEED(vkCmdSetCullMode)
        XR_VK_NEED(vkCmdSetFrontFace)
        XR_VK_NEED(vkCmdSetDepthTestEnable)
        XR_VK_NEED(vkCmdSetDepthWriteEnable)
        XR_VK_NEED(vkCmdSetDepthCompareOp)
        XR_VK_NEED(vkCmdSetStencilTestEnable)
        XR_VK_NEED(vkCmdSetStencilOp)
        XR_VK_NEED(vkCmdSetDepthBiasEnable)
#undef XR_VK_NEED
    };
    size_t i;

    for (i = 0; i < sizeof need / sizeof need[0]; i++)
        if (!*need[i].ptr)
            return need[i].name;
    return NULL;
}

static VKAPI_ATTR VkResult VKAPI_CALL boot_vkCreateInstance(
    const VkInstanceCreateInfo *ci, const VkAllocationCallbacks *alloc, VkInstance *instance)
{
    PFN_vkCreateInstance f = (PFN_vkCreateInstance)
        vkGetInstanceProcAddr(VK_NULL_HANDLE, "vkCreateInstance");
    VkResult r;

    if (!f)
        return VK_ERROR_INITIALIZATION_FAILED;
    r = f(ci, alloc, instance);
    if (r != VK_SUCCESS)
        return r;
#define XR_VK_LOAD(name) \
    if (strcmp(#name, "vkCreateInstance") && strcmp(#name, "vkEnumerateInstanceVersion") \
            && strcmp(#name, "vkEnumerateInstanceExtensionProperties") \
            && strcmp(#name, "vkEnumerateInstanceLayerProperties")) \
        xr_##name = (PFN_##name)s_gipa(*instance, #name);
    XR_VK_FUNCS(XR_VK_LOAD)
#undef XR_VK_LOAD
    s_real_create_device = (PFN_vkCreateDevice)s_gipa(*instance, "vkCreateDevice");
    xr_vkCreateDevice = boot_vkCreateDevice;
    /* The KHR names of what Vulkan 1.3 took in: the same commands. */
    if (!xr_vkCmdBeginRenderingKHR) xr_vkCmdBeginRenderingKHR = xr_vkCmdBeginRendering;
    if (!xr_vkCmdEndRenderingKHR)   xr_vkCmdEndRenderingKHR = xr_vkCmdEndRendering;
    if (!xr_vkCmdBeginRendering)    xr_vkCmdBeginRendering = xr_vkCmdBeginRenderingKHR;
    if (!xr_vkCmdEndRendering)      xr_vkCmdEndRendering = xr_vkCmdEndRenderingKHR;
    return r;
}

/* The pointers. Null until an instance exists, but for the four above. */
#define XR_VK_DEFINE(name) PFN_##name xr_##name;
XR_VK_FUNCS(XR_VK_DEFINE)
#undef XR_VK_DEFINE

__attribute__((constructor)) static void boot_pointers(void)
{
    xr_vkEnumerateInstanceVersion = boot_vkEnumerateInstanceVersion;
    xr_vkEnumerateInstanceExtensionProperties = boot_vkEnumerateInstanceExtensionProperties;
    xr_vkEnumerateInstanceLayerProperties = boot_vkEnumerateInstanceLayerProperties;
    xr_vkCreateInstance = boot_vkCreateInstance;
}

/* ---- Vulkan 1.1 stand-ins (BO-V11) ---------------------------------------
 * Dynamic rendering becomes a render pass and a framebuffer, both cached:
 * the pass by attachment formats, load/store ops and layouts, the
 * framebuffer by pass, views and size. Each attachment's layout is the same
 * before, inside and after the pass, as with vkCmdBeginRendering, so the
 * pass makes no transitions; the barriers the runtime records around its
 * passes do all of that, as they did. A framebuffer is dropped when one of
 * its views is destroyed (a recycled handle would otherwise find it). */

#define C11_MAX_COL 4
typedef struct {
    uint32_t ncol, has_ds;
    VkFormat cf[C11_MAX_COL], df;
    VkAttachmentLoadOp cl[C11_MAX_COL], dl, sl;
    VkAttachmentStoreOp cs[C11_MAX_COL], ds, ss;
    VkImageLayout clay[C11_MAX_COL], dlay;
} C11RpKey;
typedef struct {
    VkRenderPass rp;
    uint32_t w, h, layers, n;
    VkImageView v[C11_MAX_COL + 1];
} C11FbKey;

#define C11_RP_CAP 128
#define C11_FB_CAP 512
#define C11_VIEW_CAP 4096
static struct { C11RpKey k; VkRenderPass rp; } s_c11_rp[C11_RP_CAP];
static uint32_t s_c11_nrp;
static struct { C11FbKey k; VkFramebuffer fb; } s_c11_fb[C11_FB_CAP];
static uint32_t s_c11_nfb;
static struct { VkImageView v; VkFormat f; } s_c11_view[C11_VIEW_CAP];
static uint32_t s_c11_nview;
static pthread_mutex_t s_c11_mu = PTHREAD_MUTEX_INITIALIZER;
static VkDevice s_c11_dev;
static PFN_vkCmdBeginRenderPass s_c11_begin_rp;
static PFN_vkCmdEndRenderPass s_c11_end_rp;
static PFN_vkCreateImageView s_c11_create_view;
static PFN_vkDestroyImageView s_c11_destroy_view;
static PFN_vkCreateGraphicsPipelines s_c11_create_gp;

static VkFormat c11_view_format(VkImageView v)
{
    uint32_t i;
    for (i = 0; i < s_c11_nview; i++)
        if (s_c11_view[i].v == v)
            return s_c11_view[i].f;
    return VK_FORMAT_UNDEFINED;
}

static VKAPI_ATTR VkResult VKAPI_CALL c11_CreateImageView(VkDevice dev,
    const VkImageViewCreateInfo *ci, const VkAllocationCallbacks *alloc, VkImageView *out)
{
    VkResult r = s_c11_create_view(dev, ci, alloc, out);
    if (r != VK_SUCCESS)
        return r;
    pthread_mutex_lock(&s_c11_mu);
    if (s_c11_nview < C11_VIEW_CAP) {
        s_c11_view[s_c11_nview].v = *out;
        s_c11_view[s_c11_nview].f = ci->format;
        s_c11_nview++;
    } else {
        XR_ERROR("[vulkan11] more than %d image views; render passes may get the wrong format\n",
                 C11_VIEW_CAP);
    }
    pthread_mutex_unlock(&s_c11_mu);
    return r;
}

static VKAPI_ATTR void VKAPI_CALL c11_DestroyImageView(VkDevice dev, VkImageView view,
    const VkAllocationCallbacks *alloc)
{
    uint32_t i, j;
    pthread_mutex_lock(&s_c11_mu);
    for (i = 0; i < s_c11_nview; i++)
        if (s_c11_view[i].v == view) {
            s_c11_view[i] = s_c11_view[--s_c11_nview];
            break;
        }
    for (i = 0; i < s_c11_nfb; ) {
        int uses = 0;
        for (j = 0; j < s_c11_fb[i].k.n; j++)
            uses |= s_c11_fb[i].k.v[j] == view;
        if (uses) {
            xr_vkDestroyFramebuffer(dev, s_c11_fb[i].fb, NULL);
            s_c11_fb[i] = s_c11_fb[--s_c11_nfb];
        } else {
            i++;
        }
    }
    pthread_mutex_unlock(&s_c11_mu);
    s_c11_destroy_view(dev, view, alloc);
}

/* s_c11_mu held. */
static VkRenderPass c11_render_pass(const C11RpKey *k)
{
    VkAttachmentDescription ad[C11_MAX_COL + 1];
    VkAttachmentReference cr[C11_MAX_COL], dr;
    VkSubpassDescription sd;
    VkRenderPassCreateInfo ci;
    VkRenderPass rp = VK_NULL_HANDLE;
    uint32_t i, n = 0;

    for (i = 0; i < s_c11_nrp; i++)
        if (!memcmp(&s_c11_rp[i].k, k, sizeof *k))
            return s_c11_rp[i].rp;
    memset(ad, 0, sizeof ad);
    for (i = 0; i < k->ncol; i++, n++) {
        ad[n].format = k->cf[i];
        ad[n].samples = VK_SAMPLE_COUNT_1_BIT;
        ad[n].loadOp = k->cl[i];
        ad[n].storeOp = k->cs[i];
        ad[n].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        ad[n].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        ad[n].initialLayout = ad[n].finalLayout = k->clay[i];
        cr[i].attachment = n;
        cr[i].layout = k->clay[i];
    }
    if (k->has_ds) {
        ad[n].format = k->df;
        ad[n].samples = VK_SAMPLE_COUNT_1_BIT;
        ad[n].loadOp = k->dl;
        ad[n].storeOp = k->ds;
        ad[n].stencilLoadOp = k->sl;
        ad[n].stencilStoreOp = k->ss;
        ad[n].initialLayout = ad[n].finalLayout = k->dlay;
        dr.attachment = n++;
        dr.layout = k->dlay;
    }
    memset(&sd, 0, sizeof sd);
    sd.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    sd.colorAttachmentCount = k->ncol;
    sd.pColorAttachments = cr;
    sd.pDepthStencilAttachment = k->has_ds ? &dr : NULL;
    memset(&ci, 0, sizeof ci);
    ci.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
    ci.attachmentCount = n;
    ci.pAttachments = ad;
    ci.subpassCount = 1;
    ci.pSubpasses = &sd;
    if (xr_vkCreateRenderPass(s_c11_dev, &ci, NULL, &rp) != VK_SUCCESS)
        return VK_NULL_HANDLE;
    if (s_c11_nrp < C11_RP_CAP) {
        s_c11_rp[s_c11_nrp].k = *k;
        s_c11_rp[s_c11_nrp].rp = rp;
        s_c11_nrp++;
    }
    /* shortcut: a pass past the cap is made again each time and leaks; 128
     * distinct passes have not been seen, raise C11_RP_CAP if they are. */
    return rp;
}

static VkImageLayout c11_layout(VkImageLayout l, int depth)
{
    /* 1.3's generic attachment layout has no 1.1 name. */
    if (l == VK_IMAGE_LAYOUT_ATTACHMENT_OPTIMAL)
        return depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL
                     : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    if (l == VK_IMAGE_LAYOUT_READ_ONLY_OPTIMAL)
        return depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                     : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    return l;
}

static VKAPI_ATTR void VKAPI_CALL c11_CmdBeginRendering(VkCommandBuffer cb,
                                                       const VkRenderingInfo *ri)
{
    C11RpKey k;
    C11FbKey f;
    VkClearValue cv[C11_MAX_COL + 1];
    const VkRenderingAttachmentInfo *da = ri->pDepthAttachment, *sa = ri->pStencilAttachment;
    VkRenderPassBeginInfo bi;
    VkFramebuffer fb = VK_NULL_HANDLE;
    uint32_t i;

    if (da && !da->imageView)
        da = NULL;
    if (sa && !sa->imageView)
        sa = NULL;
    memset(&k, 0, sizeof k);
    memset(&f, 0, sizeof f);
    memset(cv, 0, sizeof cv);
    k.ncol = ri->colorAttachmentCount < C11_MAX_COL ? ri->colorAttachmentCount : C11_MAX_COL;
    pthread_mutex_lock(&s_c11_mu);
    for (i = 0; i < k.ncol; i++) {
        const VkRenderingAttachmentInfo *a = &ri->pColorAttachments[i];
        k.cf[i] = c11_view_format(a->imageView);
        k.cl[i] = a->loadOp;
        k.cs[i] = a->storeOp == VK_ATTACHMENT_STORE_OP_NONE ? VK_ATTACHMENT_STORE_OP_STORE : a->storeOp;
        k.clay[i] = c11_layout(a->imageLayout, 0);
        f.v[f.n++] = a->imageView;
        cv[i] = a->clearValue;
    }
    if (da || sa) {
        const VkRenderingAttachmentInfo *a = da ? da : sa;
        k.has_ds = 1;
        k.df = c11_view_format(a->imageView);
        k.dlay = c11_layout(a->imageLayout, 1);
        /* An aspect the caller leaves out keeps its contents, as it does
         * when dynamic rendering does not touch it. */
        k.dl = da ? da->loadOp : VK_ATTACHMENT_LOAD_OP_LOAD;
        k.ds = da && da->storeOp != VK_ATTACHMENT_STORE_OP_NONE ? da->storeOp : VK_ATTACHMENT_STORE_OP_STORE;
        k.sl = sa ? sa->loadOp : VK_ATTACHMENT_LOAD_OP_LOAD;
        k.ss = sa && sa->storeOp != VK_ATTACHMENT_STORE_OP_NONE ? sa->storeOp : VK_ATTACHMENT_STORE_OP_STORE;
        cv[k.ncol].depthStencil.depth = da ? da->clearValue.depthStencil.depth : 0.0f;
        cv[k.ncol].depthStencil.stencil = sa ? sa->clearValue.depthStencil.stencil : 0u;
        f.v[f.n++] = a->imageView;
    }
    f.rp = c11_render_pass(&k);
    f.w = ri->renderArea.offset.x + ri->renderArea.extent.width;
    f.h = ri->renderArea.offset.y + ri->renderArea.extent.height;
    f.layers = ri->layerCount ? ri->layerCount : 1;
    for (i = 0; i < s_c11_nfb; i++)
        if (!memcmp(&s_c11_fb[i].k, &f, sizeof f)) {
            fb = s_c11_fb[i].fb;
            break;
        }
    if (!fb && f.rp) {
        VkFramebufferCreateInfo fci;
        memset(&fci, 0, sizeof fci);
        fci.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
        fci.renderPass = f.rp;
        fci.attachmentCount = f.n;
        fci.pAttachments = f.v;
        fci.width = f.w;
        fci.height = f.h;
        fci.layers = f.layers;
        if (xr_vkCreateFramebuffer(s_c11_dev, &fci, NULL, &fb) == VK_SUCCESS) {
            if (s_c11_nfb == C11_FB_CAP) {
                /* shortcut: drops the oldest framebuffer, which a frame in
                 * flight may still use; not reached while views are freed. */
                XR_ERROR("[vulkan11] framebuffer cache full\n");
                xr_vkDestroyFramebuffer(s_c11_dev, s_c11_fb[0].fb, NULL);
                s_c11_fb[0] = s_c11_fb[--s_c11_nfb];
            }
            s_c11_fb[s_c11_nfb].k = f;
            s_c11_fb[s_c11_nfb].fb = fb;
            s_c11_nfb++;
        }
    }
    pthread_mutex_unlock(&s_c11_mu);
    if (!fb) {
        static int said;
        if (!said++)
            XR_ERROR("[vulkan11] no render pass or framebuffer for a pass; its draws are lost\n");
        return;
    }
    memset(&bi, 0, sizeof bi);
    bi.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
    bi.renderPass = f.rp;
    bi.framebuffer = fb;
    bi.renderArea = ri->renderArea;
    bi.clearValueCount = f.n;
    bi.pClearValues = cv;
    s_c11_begin_rp(cb, &bi, VK_SUBPASS_CONTENTS_INLINE);
}

static VKAPI_ATTR void VKAPI_CALL c11_CmdEndRendering(VkCommandBuffer cb)
{
    s_c11_end_rp(cb);
}

/* A pipeline made for dynamic rendering gets a compatible render pass:
 * compatibility looks at formats and samples only. */
static VKAPI_ATTR VkResult VKAPI_CALL c11_CreateGraphicsPipelines(VkDevice dev,
    VkPipelineCache cache, uint32_t n, const VkGraphicsPipelineCreateInfo *ci,
    const VkAllocationCallbacks *alloc, VkPipeline *out)
{
    VkResult r = VK_SUCCESS;
    uint32_t i;

    for (i = 0; i < n; i++) {
        VkGraphicsPipelineCreateInfo c = ci[i];
        const VkBaseInStructure *s = (const VkBaseInStructure *)c.pNext;
        if (!c.renderPass && s && s->sType == VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO) {
            const VkPipelineRenderingCreateInfo *pr = (const VkPipelineRenderingCreateInfo *)s;
            C11RpKey k;
            uint32_t j;
            memset(&k, 0, sizeof k);
            k.ncol = pr->colorAttachmentCount < C11_MAX_COL ? pr->colorAttachmentCount : C11_MAX_COL;
            for (j = 0; j < k.ncol; j++) {
                k.cf[j] = pr->pColorAttachmentFormats[j];
                k.cl[j] = VK_ATTACHMENT_LOAD_OP_LOAD;
                k.cs[j] = VK_ATTACHMENT_STORE_OP_STORE;
                k.clay[j] = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            }
            if (pr->depthAttachmentFormat || pr->stencilAttachmentFormat) {
                k.has_ds = 1;
                k.df = pr->depthAttachmentFormat ? pr->depthAttachmentFormat : pr->stencilAttachmentFormat;
                k.dl = k.sl = VK_ATTACHMENT_LOAD_OP_LOAD;
                k.ds = k.ss = VK_ATTACHMENT_STORE_OP_STORE;
                k.dlay = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            }
            pthread_mutex_lock(&s_c11_mu);
            c.renderPass = c11_render_pass(&k);
            pthread_mutex_unlock(&s_c11_mu);
            c.subpass = 0;
            c.pNext = s->pNext;
        }
        r = s_c11_create_gp(dev, cache, 1, &c, alloc, &out[i]);
        if (r != VK_SUCCESS)
            return r;
    }
    return r;
}

/* synchronization2's 64-bit stages and accesses in 1.0's 32 bits. */
static VkPipelineStageFlags c11_stage(VkPipelineStageFlags2 s, int src)
{
    VkPipelineStageFlags o = (VkPipelineStageFlags)(s & 0x7FFFFFFFull);
    if (s & (VK_PIPELINE_STAGE_2_COPY_BIT | VK_PIPELINE_STAGE_2_RESOLVE_BIT
             | VK_PIPELINE_STAGE_2_BLIT_BIT | VK_PIPELINE_STAGE_2_CLEAR_BIT))
        o |= VK_PIPELINE_STAGE_TRANSFER_BIT;
    if (s & (VK_PIPELINE_STAGE_2_INDEX_INPUT_BIT | VK_PIPELINE_STAGE_2_VERTEX_ATTRIBUTE_INPUT_BIT))
        o |= VK_PIPELINE_STAGE_VERTEX_INPUT_BIT;
    if (s & VK_PIPELINE_STAGE_2_PRE_RASTERIZATION_SHADERS_BIT)
        o |= VK_PIPELINE_STAGE_VERTEX_SHADER_BIT | VK_PIPELINE_STAGE_GEOMETRY_SHADER_BIT;
    if (!o)     /* NONE */
        o = src ? VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT : VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    return o;
}

static VkAccessFlags c11_access(VkAccessFlags2 a)
{
    VkAccessFlags o = (VkAccessFlags)(a & 0x7FFFFFFFull);
    if (a & (VK_ACCESS_2_SHADER_SAMPLED_READ_BIT | VK_ACCESS_2_SHADER_STORAGE_READ_BIT))
        o |= VK_ACCESS_SHADER_READ_BIT;
    if (a & VK_ACCESS_2_SHADER_STORAGE_WRITE_BIT)
        o |= VK_ACCESS_SHADER_WRITE_BIT;
    return o;
}

static VKAPI_ATTR void VKAPI_CALL c11_CmdPipelineBarrier2(VkCommandBuffer cb,
                                                         const VkDependencyInfo *di)
{
    VkMemoryBarrier mb[8];
    VkBufferMemoryBarrier bb[8];
    VkImageMemoryBarrier ib[16];
    VkPipelineStageFlags src = 0, dst = 0;
    uint32_t i, nm = di->memoryBarrierCount, nb = di->bufferMemoryBarrierCount,
             ni = di->imageMemoryBarrierCount;

    if (nm > 8 || nb > 8 || ni > 16) {
        /* shortcut: fixed arrays; the runtime records at most a few per call. */
        XR_ERROR("[vulkan11] barrier with %u/%u/%u entries cut to 8/8/16\n", nm, nb, ni);
        nm = nm > 8 ? 8 : nm;
        nb = nb > 8 ? 8 : nb;
        ni = ni > 16 ? 16 : ni;
    }
    for (i = 0; i < nm; i++) {
        const VkMemoryBarrier2 *s = &di->pMemoryBarriers[i];
        mb[i].sType = VK_STRUCTURE_TYPE_MEMORY_BARRIER;
        mb[i].pNext = NULL;
        mb[i].srcAccessMask = c11_access(s->srcAccessMask);
        mb[i].dstAccessMask = c11_access(s->dstAccessMask);
        src |= c11_stage(s->srcStageMask, 1);
        dst |= c11_stage(s->dstStageMask, 0);
    }
    for (i = 0; i < nb; i++) {
        const VkBufferMemoryBarrier2 *s = &di->pBufferMemoryBarriers[i];
        bb[i].sType = VK_STRUCTURE_TYPE_BUFFER_MEMORY_BARRIER;
        bb[i].pNext = NULL;
        bb[i].srcAccessMask = c11_access(s->srcAccessMask);
        bb[i].dstAccessMask = c11_access(s->dstAccessMask);
        bb[i].srcQueueFamilyIndex = s->srcQueueFamilyIndex;
        bb[i].dstQueueFamilyIndex = s->dstQueueFamilyIndex;
        bb[i].buffer = s->buffer;
        bb[i].offset = s->offset;
        bb[i].size = s->size;
        src |= c11_stage(s->srcStageMask, 1);
        dst |= c11_stage(s->dstStageMask, 0);
    }
    for (i = 0; i < ni; i++) {
        const VkImageMemoryBarrier2 *s = &di->pImageMemoryBarriers[i];
        int depth = (s->subresourceRange.aspectMask
                     & (VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT)) != 0;
        ib[i].sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
        ib[i].pNext = NULL;
        ib[i].srcAccessMask = c11_access(s->srcAccessMask);
        ib[i].dstAccessMask = c11_access(s->dstAccessMask);
        ib[i].oldLayout = c11_layout(s->oldLayout, depth);
        ib[i].newLayout = c11_layout(s->newLayout, depth);
        ib[i].srcQueueFamilyIndex = s->srcQueueFamilyIndex;
        ib[i].dstQueueFamilyIndex = s->dstQueueFamilyIndex;
        ib[i].image = s->image;
        ib[i].subresourceRange = s->subresourceRange;
        src |= c11_stage(s->srcStageMask, 1);
        dst |= c11_stage(s->dstStageMask, 0);
    }
    if (!src)
        src = VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT;
    if (!dst)
        dst = VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT;
    xr_vkCmdPipelineBarrier(cb, src, dst, di->dependencyFlags, nm, mb, nb, bb, ni, ib);
}

static int s_c11_warned;
static VKAPI_ATTR void VKAPI_CALL c11_no_dyn_state(void)
{
    if (!s_c11_warned++)
        XR_ERROR("[vulkan11] an extended dynamic state command was called; it is ignored\n");
}

void xr_vk_compat11_install(VkDevice dev)
{
    PFN_vkVoidFunction p;

    s_c11_dev = dev;
    s_c11_begin_rp = (PFN_vkCmdBeginRenderPass)xr_vkGetDeviceProcAddr(dev, "vkCmdBeginRenderPass");
    s_c11_end_rp = (PFN_vkCmdEndRenderPass)xr_vkGetDeviceProcAddr(dev, "vkCmdEndRenderPass");
    s_c11_create_view = xr_vkCreateImageView;
    s_c11_destroy_view = xr_vkDestroyImageView;
    s_c11_create_gp = xr_vkCreateGraphicsPipelines;
    xr_vkCreateImageView = c11_CreateImageView;
    xr_vkDestroyImageView = c11_DestroyImageView;
    xr_vkCreateGraphicsPipelines = c11_CreateGraphicsPipelines;
    xr_vkCmdBeginRendering = xr_vkCmdBeginRenderingKHR = c11_CmdBeginRendering;
    xr_vkCmdEndRendering = xr_vkCmdEndRenderingKHR = c11_CmdEndRendering;
    xr_vkCmdPipelineBarrier2 = c11_CmdPipelineBarrier2;
    /* The 1.2 commands the runtime uses, by their extensions' names. */
    if ((p = xr_vkGetDeviceProcAddr(dev, "vkWaitSemaphoresKHR")) != NULL)
        xr_vkWaitSemaphores = (PFN_vkWaitSemaphores)p;
    if ((p = xr_vkGetDeviceProcAddr(dev, "vkGetSemaphoreCounterValueKHR")) != NULL)
        xr_vkGetSemaphoreCounterValue = (PFN_vkGetSemaphoreCounterValue)p;
    if ((p = xr_vkGetDeviceProcAddr(dev, "vkResetQueryPoolEXT")) != NULL)
        xr_vkResetQueryPool = (PFN_vkResetQueryPool)p;
    xr_vkCmdSetCullMode = (PFN_vkCmdSetCullMode)(void *)c11_no_dyn_state;
    xr_vkCmdSetFrontFace = (PFN_vkCmdSetFrontFace)(void *)c11_no_dyn_state;
    xr_vkCmdSetDepthTestEnable = (PFN_vkCmdSetDepthTestEnable)(void *)c11_no_dyn_state;
    xr_vkCmdSetDepthWriteEnable = (PFN_vkCmdSetDepthWriteEnable)(void *)c11_no_dyn_state;
    xr_vkCmdSetDepthCompareOp = (PFN_vkCmdSetDepthCompareOp)(void *)c11_no_dyn_state;
    xr_vkCmdSetStencilTestEnable = (PFN_vkCmdSetStencilTestEnable)(void *)c11_no_dyn_state;
    xr_vkCmdSetStencilOp = (PFN_vkCmdSetStencilOp)(void *)c11_no_dyn_state;
    xr_vkCmdSetDepthBiasEnable = (PFN_vkCmdSetDepthBiasEnable)(void *)c11_no_dyn_state;
    if (!s_c11_begin_rp || !s_c11_end_rp)
        XR_ERROR("[vulkan11] the device has no vkCmdBeginRenderPass\n");
}

#else
typedef int xr_vk_dyn_unused;
#endif
