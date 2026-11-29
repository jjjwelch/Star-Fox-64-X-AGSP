/*
 * Late binding for the DRM/GBM calls made by SDL's KMS/DRM driver.
 * Which console library exports which of these differs (libmali, libdrm, libgbm), so each call is
 * forwarded through a stub that looks the real function up the first time it is used.
 * Generated list; one stub per name.
 */
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdio.h>

static const char *const sNames[] = {
    "drmAuthMagic",
    "drmDropMaster",
    "drmGetCap",
    "drmHandleEvent",
    "drmModeAddFB",
    "drmModeAddFB2",
    "drmModeAddFB2WithModifiers",
    "drmModeCrtcGetGamma",
    "drmModeCrtcSetGamma",
    "drmModeFreeConnector",
    "drmModeFreeCrtc",
    "drmModeFreeEncoder",
    "drmModeFreeFB",
    "drmModeFreeObjectProperties",
    "drmModeFreePlane",
    "drmModeFreePlaneResources",
    "drmModeFreeProperty",
    "drmModeFreeResources",
    "drmModeGetConnector",
    "drmModeGetCrtc",
    "drmModeGetEncoder",
    "drmModeGetFB",
    "drmModeGetPlane",
    "drmModeGetPlaneResources",
    "drmModeGetProperty",
    "drmModeGetResources",
    "drmModeMoveCursor",
    "drmModeObjectGetProperties",
    "drmModeObjectSetProperty",
    "drmModePageFlip",
    "drmModeRmFB",
    "drmModeSetCrtc",
    "drmModeSetCursor",
    "drmModeSetCursor2",
    "drmModeSetPlane",
    "drmSetClientCap",
    "drmSetMaster",
    "drmWaitVBlank",
    "gbm_bo_create",
    "gbm_bo_destroy",
    "gbm_bo_get_device",
    "gbm_bo_get_format",
    "gbm_bo_get_handle",
    "gbm_bo_get_handle_for_plane",
    "gbm_bo_get_height",
    "gbm_bo_get_modifier",
    "gbm_bo_get_offset",
    "gbm_bo_get_plane_count",
    "gbm_bo_get_stride",
    "gbm_bo_get_stride_for_plane",
    "gbm_bo_get_user_data",
    "gbm_bo_get_width",
    "gbm_bo_set_user_data",
    "gbm_bo_write",
    "gbm_create_device",
    "gbm_device_destroy",
    "gbm_device_is_format_supported",
    "gbm_surface_create",
    "gbm_surface_destroy",
    "gbm_surface_lock_front_buffer",
    "gbm_surface_release_buffer",
};
#define NNAMES (sizeof(sNames) / sizeof(sNames[0]))
static void *sFn[NNAMES];

static long missing_call(void) { return 0; }

void *sf64_drm_resolve(unsigned i)
{
    static const char *const libs[] = { "libmali.so.1", "libdrm.so.2", "libgbm.so.1", "libdrm.so", "libgbm.so", 0 };
    void *f = 0;
    if (i >= NNAMES)
        return (void *)missing_call;
    if (sFn[i])
        return sFn[i];
    for (int k = 0; libs[k] && !f; k++)
    {
        void *h = dlopen(libs[k], RTLD_NOW | RTLD_GLOBAL);
        if (h)
            f = dlsym(h, sNames[i]);
    }
    if (!f)
    {
        fprintf(stderr, "drm: %s not found in any console library\n", sNames[i]);
        f = (void *)missing_call;
    }
    sFn[i] = f;
    return f;
}

__asm__(".arm\n.text\n"
    ".global drmAuthMagic\n.type drmAuthMagic,%function\ndrmAuthMagic:\n push {r0-r3,r4,lr}\n mov r0,#0\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmDropMaster\n.type drmDropMaster,%function\ndrmDropMaster:\n push {r0-r3,r4,lr}\n mov r0,#1\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmGetCap\n.type drmGetCap,%function\ndrmGetCap:\n push {r0-r3,r4,lr}\n mov r0,#2\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmHandleEvent\n.type drmHandleEvent,%function\ndrmHandleEvent:\n push {r0-r3,r4,lr}\n mov r0,#3\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeAddFB\n.type drmModeAddFB,%function\ndrmModeAddFB:\n push {r0-r3,r4,lr}\n mov r0,#4\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeAddFB2\n.type drmModeAddFB2,%function\ndrmModeAddFB2:\n push {r0-r3,r4,lr}\n mov r0,#5\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeAddFB2WithModifiers\n.type drmModeAddFB2WithModifiers,%function\ndrmModeAddFB2WithModifiers:\n push {r0-r3,r4,lr}\n mov r0,#6\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeCrtcGetGamma\n.type drmModeCrtcGetGamma,%function\ndrmModeCrtcGetGamma:\n push {r0-r3,r4,lr}\n mov r0,#7\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeCrtcSetGamma\n.type drmModeCrtcSetGamma,%function\ndrmModeCrtcSetGamma:\n push {r0-r3,r4,lr}\n mov r0,#8\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeFreeConnector\n.type drmModeFreeConnector,%function\ndrmModeFreeConnector:\n push {r0-r3,r4,lr}\n mov r0,#9\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeFreeCrtc\n.type drmModeFreeCrtc,%function\ndrmModeFreeCrtc:\n push {r0-r3,r4,lr}\n mov r0,#10\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeFreeEncoder\n.type drmModeFreeEncoder,%function\ndrmModeFreeEncoder:\n push {r0-r3,r4,lr}\n mov r0,#11\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeFreeFB\n.type drmModeFreeFB,%function\ndrmModeFreeFB:\n push {r0-r3,r4,lr}\n mov r0,#12\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeFreeObjectProperties\n.type drmModeFreeObjectProperties,%function\ndrmModeFreeObjectProperties:\n push {r0-r3,r4,lr}\n mov r0,#13\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeFreePlane\n.type drmModeFreePlane,%function\ndrmModeFreePlane:\n push {r0-r3,r4,lr}\n mov r0,#14\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeFreePlaneResources\n.type drmModeFreePlaneResources,%function\ndrmModeFreePlaneResources:\n push {r0-r3,r4,lr}\n mov r0,#15\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeFreeProperty\n.type drmModeFreeProperty,%function\ndrmModeFreeProperty:\n push {r0-r3,r4,lr}\n mov r0,#16\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeFreeResources\n.type drmModeFreeResources,%function\ndrmModeFreeResources:\n push {r0-r3,r4,lr}\n mov r0,#17\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeGetConnector\n.type drmModeGetConnector,%function\ndrmModeGetConnector:\n push {r0-r3,r4,lr}\n mov r0,#18\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeGetCrtc\n.type drmModeGetCrtc,%function\ndrmModeGetCrtc:\n push {r0-r3,r4,lr}\n mov r0,#19\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeGetEncoder\n.type drmModeGetEncoder,%function\ndrmModeGetEncoder:\n push {r0-r3,r4,lr}\n mov r0,#20\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeGetFB\n.type drmModeGetFB,%function\ndrmModeGetFB:\n push {r0-r3,r4,lr}\n mov r0,#21\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeGetPlane\n.type drmModeGetPlane,%function\ndrmModeGetPlane:\n push {r0-r3,r4,lr}\n mov r0,#22\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeGetPlaneResources\n.type drmModeGetPlaneResources,%function\ndrmModeGetPlaneResources:\n push {r0-r3,r4,lr}\n mov r0,#23\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeGetProperty\n.type drmModeGetProperty,%function\ndrmModeGetProperty:\n push {r0-r3,r4,lr}\n mov r0,#24\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeGetResources\n.type drmModeGetResources,%function\ndrmModeGetResources:\n push {r0-r3,r4,lr}\n mov r0,#25\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeMoveCursor\n.type drmModeMoveCursor,%function\ndrmModeMoveCursor:\n push {r0-r3,r4,lr}\n mov r0,#26\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeObjectGetProperties\n.type drmModeObjectGetProperties,%function\ndrmModeObjectGetProperties:\n push {r0-r3,r4,lr}\n mov r0,#27\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeObjectSetProperty\n.type drmModeObjectSetProperty,%function\ndrmModeObjectSetProperty:\n push {r0-r3,r4,lr}\n mov r0,#28\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModePageFlip\n.type drmModePageFlip,%function\ndrmModePageFlip:\n push {r0-r3,r4,lr}\n mov r0,#29\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeRmFB\n.type drmModeRmFB,%function\ndrmModeRmFB:\n push {r0-r3,r4,lr}\n mov r0,#30\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeSetCrtc\n.type drmModeSetCrtc,%function\ndrmModeSetCrtc:\n push {r0-r3,r4,lr}\n mov r0,#31\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeSetCursor\n.type drmModeSetCursor,%function\ndrmModeSetCursor:\n push {r0-r3,r4,lr}\n mov r0,#32\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeSetCursor2\n.type drmModeSetCursor2,%function\ndrmModeSetCursor2:\n push {r0-r3,r4,lr}\n mov r0,#33\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmModeSetPlane\n.type drmModeSetPlane,%function\ndrmModeSetPlane:\n push {r0-r3,r4,lr}\n mov r0,#34\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmSetClientCap\n.type drmSetClientCap,%function\ndrmSetClientCap:\n push {r0-r3,r4,lr}\n mov r0,#35\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmSetMaster\n.type drmSetMaster,%function\ndrmSetMaster:\n push {r0-r3,r4,lr}\n mov r0,#36\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global drmWaitVBlank\n.type drmWaitVBlank,%function\ndrmWaitVBlank:\n push {r0-r3,r4,lr}\n mov r0,#37\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_bo_create\n.type gbm_bo_create,%function\ngbm_bo_create:\n push {r0-r3,r4,lr}\n mov r0,#38\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_bo_destroy\n.type gbm_bo_destroy,%function\ngbm_bo_destroy:\n push {r0-r3,r4,lr}\n mov r0,#39\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_bo_get_device\n.type gbm_bo_get_device,%function\ngbm_bo_get_device:\n push {r0-r3,r4,lr}\n mov r0,#40\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_bo_get_format\n.type gbm_bo_get_format,%function\ngbm_bo_get_format:\n push {r0-r3,r4,lr}\n mov r0,#41\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_bo_get_handle\n.type gbm_bo_get_handle,%function\ngbm_bo_get_handle:\n push {r0-r3,r4,lr}\n mov r0,#42\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_bo_get_handle_for_plane\n.type gbm_bo_get_handle_for_plane,%function\ngbm_bo_get_handle_for_plane:\n push {r0-r3,r4,lr}\n mov r0,#43\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_bo_get_height\n.type gbm_bo_get_height,%function\ngbm_bo_get_height:\n push {r0-r3,r4,lr}\n mov r0,#44\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_bo_get_modifier\n.type gbm_bo_get_modifier,%function\ngbm_bo_get_modifier:\n push {r0-r3,r4,lr}\n mov r0,#45\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_bo_get_offset\n.type gbm_bo_get_offset,%function\ngbm_bo_get_offset:\n push {r0-r3,r4,lr}\n mov r0,#46\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_bo_get_plane_count\n.type gbm_bo_get_plane_count,%function\ngbm_bo_get_plane_count:\n push {r0-r3,r4,lr}\n mov r0,#47\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_bo_get_stride\n.type gbm_bo_get_stride,%function\ngbm_bo_get_stride:\n push {r0-r3,r4,lr}\n mov r0,#48\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_bo_get_stride_for_plane\n.type gbm_bo_get_stride_for_plane,%function\ngbm_bo_get_stride_for_plane:\n push {r0-r3,r4,lr}\n mov r0,#49\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_bo_get_user_data\n.type gbm_bo_get_user_data,%function\ngbm_bo_get_user_data:\n push {r0-r3,r4,lr}\n mov r0,#50\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_bo_get_width\n.type gbm_bo_get_width,%function\ngbm_bo_get_width:\n push {r0-r3,r4,lr}\n mov r0,#51\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_bo_set_user_data\n.type gbm_bo_set_user_data,%function\ngbm_bo_set_user_data:\n push {r0-r3,r4,lr}\n mov r0,#52\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_bo_write\n.type gbm_bo_write,%function\ngbm_bo_write:\n push {r0-r3,r4,lr}\n mov r0,#53\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_create_device\n.type gbm_create_device,%function\ngbm_create_device:\n push {r0-r3,r4,lr}\n mov r0,#54\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_device_destroy\n.type gbm_device_destroy,%function\ngbm_device_destroy:\n push {r0-r3,r4,lr}\n mov r0,#55\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_device_is_format_supported\n.type gbm_device_is_format_supported,%function\ngbm_device_is_format_supported:\n push {r0-r3,r4,lr}\n mov r0,#56\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_surface_create\n.type gbm_surface_create,%function\ngbm_surface_create:\n push {r0-r3,r4,lr}\n mov r0,#57\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_surface_destroy\n.type gbm_surface_destroy,%function\ngbm_surface_destroy:\n push {r0-r3,r4,lr}\n mov r0,#58\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_surface_lock_front_buffer\n.type gbm_surface_lock_front_buffer,%function\ngbm_surface_lock_front_buffer:\n push {r0-r3,r4,lr}\n mov r0,#59\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
    ".global gbm_surface_release_buffer\n.type gbm_surface_release_buffer,%function\ngbm_surface_release_buffer:\n push {r0-r3,r4,lr}\n mov r0,#60\n bl sf64_drm_resolve\n mov r12,r0\n pop {r0-r3,r4,lr}\n bx r12\n"
);
