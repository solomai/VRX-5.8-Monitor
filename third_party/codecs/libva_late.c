// SPDX-License-Identifier: GPL-2.0-only
// libva, which FFmpeg calls for VAAPI, is loaded at run time. If the recording library depended on it directly, the app
// would not start at all without the libva2 package; this way only VAAPI is missing.
#include <dlfcn.h>
#include <va/va.h>
#include <va/va_drm.h>
#include <va/va_str.h>

static void *find(const char *library, const char *name) {
    void *const from = dlopen(library, RTLD_NOW | RTLD_LOCAL);  // a repeated call returns the same
    return from ? dlsym(from, name) : 0;
}

#define LATE(library, type, name, parameters, values, otherwise)   \
    type name parameters {                                         \
        static type(*real) parameters;                             \
        if (!real) *(void **)&real = find(library, #name);         \
        return real ? real values : otherwise;                     \
    }
#define VA(name, parameters, values) LATE("libva.so.2", VAStatus, name, parameters, values, VA_STATUS_ERROR_UNIMPLEMENTED)

VA(vaAcquireBufferHandle, (VADisplay dpy, VABufferID buf_id, VABufferInfo *buf_info), (dpy, buf_id, buf_info))
VA(vaBeginPicture, (VADisplay dpy, VAContextID context, VASurfaceID render_target), (dpy, context, render_target))
VA(vaCreateBuffer, (VADisplay dpy, VAContextID context, VABufferType type, unsigned int size, unsigned int num_elements, void *data, VABufferID *buf_id), (dpy, context, type, size, num_elements, data, buf_id))
VA(vaCreateConfig, (VADisplay dpy, VAProfile profile, VAEntrypoint entrypoint, VAConfigAttrib *attrib_list, int num_attribs, VAConfigID *config_id), (dpy, profile, entrypoint, attrib_list, num_attribs, config_id))
VA(vaCreateContext, (VADisplay dpy, VAConfigID config_id, int picture_width, int picture_height, int flag, VASurfaceID *render_targets, int num_render_targets, VAContextID *context), (dpy, config_id, picture_width, picture_height, flag, render_targets, num_render_targets, context))
VA(vaCreateImage, (VADisplay dpy, VAImageFormat *format, int width, int height, VAImage *image), (dpy, format, width, height, image))
VA(vaCreateSurfaces, (VADisplay dpy, unsigned int format, unsigned int width, unsigned int height, VASurfaceID *surfaces, unsigned int num_surfaces, VASurfaceAttrib *attrib_list, unsigned int num_attribs), (dpy, format, width, height, surfaces, num_surfaces, attrib_list, num_attribs))
VA(vaDeriveImage, (VADisplay dpy, VASurfaceID surface, VAImage *image), (dpy, surface, image))
VA(vaDestroyBuffer, (VADisplay dpy, VABufferID buffer_id), (dpy, buffer_id))
VA(vaDestroyConfig, (VADisplay dpy, VAConfigID config_id), (dpy, config_id))
VA(vaDestroyContext, (VADisplay dpy, VAContextID context), (dpy, context))
VA(vaDestroyImage, (VADisplay dpy, VAImageID image), (dpy, image))
VA(vaDestroySurfaces, (VADisplay dpy, VASurfaceID *surfaces, int num_surfaces), (dpy, surfaces, num_surfaces))
VA(vaEndPicture, (VADisplay dpy, VAContextID context), (dpy, context))
VA(vaExportSurfaceHandle, (VADisplay dpy, VASurfaceID surface_id, uint32_t mem_type, uint32_t flags, void *descriptor), (dpy, surface_id, mem_type, flags, descriptor))
VA(vaGetConfigAttributes, (VADisplay dpy, VAProfile profile, VAEntrypoint entrypoint, VAConfigAttrib *attrib_list, int num_attribs), (dpy, profile, entrypoint, attrib_list, num_attribs))
VA(vaGetImage, (VADisplay dpy, VASurfaceID surface, int x, int y, unsigned int width, unsigned int height, VAImageID image), (dpy, surface, x, y, width, height, image))
VA(vaInitialize, (VADisplay dpy, int *major_version, int *minor_version), (dpy, major_version, minor_version))
VA(vaMapBuffer, (VADisplay dpy, VABufferID buf_id, void **pbuf), (dpy, buf_id, pbuf))
VA(vaPutImage, (VADisplay dpy, VASurfaceID surface, VAImageID image, int src_x, int src_y, unsigned int src_width, unsigned int src_height, int dest_x, int dest_y, unsigned int dest_width, unsigned int dest_height), (dpy, surface, image, src_x, src_y, src_width, src_height, dest_x, dest_y, dest_width, dest_height))
VA(vaQueryConfigEntrypoints, (VADisplay dpy, VAProfile profile, VAEntrypoint *entrypoint_list, int *num_entrypoints), (dpy, profile, entrypoint_list, num_entrypoints))
VA(vaQueryConfigProfiles, (VADisplay dpy, VAProfile *profile_list, int *num_profiles), (dpy, profile_list, num_profiles))
VA(vaQueryImageFormats, (VADisplay dpy, VAImageFormat *format_list, int *num_formats), (dpy, format_list, num_formats))
VA(vaQuerySurfaceAttributes, (VADisplay dpy, VAConfigID config, VASurfaceAttrib *attrib_list, unsigned int *num_attribs), (dpy, config, attrib_list, num_attribs))
VA(vaReleaseBufferHandle, (VADisplay dpy, VABufferID buf_id), (dpy, buf_id))
VA(vaRenderPicture, (VADisplay dpy, VAContextID context, VABufferID *buffers, int num_buffers), (dpy, context, buffers, num_buffers))
VA(vaSetDriverName, (VADisplay dpy, char *driver_name), (dpy, driver_name))
VA(vaSyncBuffer, (VADisplay dpy, VABufferID buf_id, uint64_t timeout_ns), (dpy, buf_id, timeout_ns))
VA(vaSyncSurface, (VADisplay dpy, VASurfaceID render_target), (dpy, render_target))
VA(vaTerminate, (VADisplay dpy), (dpy))
VA(vaUnmapBuffer, (VADisplay dpy, VABufferID buf_id), (dpy, buf_id))
LATE("libva.so.2", int, vaMaxNumEntrypoints, (VADisplay dpy), (dpy), 0)
LATE("libva.so.2", int, vaMaxNumImageFormats, (VADisplay dpy), (dpy), 0)
LATE("libva.so.2", int, vaMaxNumProfiles, (VADisplay dpy), (dpy), 0)
LATE("libva.so.2", const char *, vaQueryVendorString, (VADisplay dpy), (dpy), "libva")
LATE("libva.so.2", const char *, vaEntrypointStr, (VAEntrypoint entrypoint), (entrypoint), "libva")
LATE("libva.so.2", const char *, vaErrorStr, (VAStatus error_status), (error_status), "libva")
LATE("libva.so.2", const char *, vaProfileStr, (VAProfile profile), (profile), "libva")
LATE("libva.so.2", VAMessageCallback, vaSetErrorCallback, (VADisplay dpy, VAMessageCallback callback, void *user_context), (dpy, callback, user_context), 0)
LATE("libva.so.2", VAMessageCallback, vaSetInfoCallback, (VADisplay dpy, VAMessageCallback callback, void *user_context), (dpy, callback, user_context), 0)
LATE("libva-drm.so.2", VADisplay, vaGetDisplayDRM, (int fd), (fd), 0)
