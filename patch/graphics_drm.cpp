/*
 * Copyright (C) 2015 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

/*
 * Standard DRM atomic-modeset backend matching Unisoc A17 sprdlibminui.so
 * (MinuiBackendDrm: FB_ID, CRTC_ID, SRC_X/Y/W/H, CRTC_X/Y/W/H, MODE_ID, ACTIVE)
 * with automatic fallback to legacy drmModeSetCrtc (no infinite poll(-1)).
 */

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/cdefs.h>
#include <sys/mman.h>
#include <sys/types.h>
#include <unistd.h>

#include <drm_fourcc.h>
#include <pixelflinger/pixelflinger.h>
#include <xf86drm.h>
#include <xf86drmMode.h>

#include "graphics.h"
#include "minuitwrp/minui.h"

#define ARRAY_SIZE(A) (sizeof(A) / sizeof(*(A)))

struct drm_surface {
    GRSurface base;
    uint32_t fb_id;
    uint32_t handle;
};

static drm_surface* drm_surfaces[2] = {nullptr, nullptr};
static int current_buffer = 0;
static GRSurface* draw_buf = nullptr;

static drmModeCrtc* main_monitor_crtc = nullptr;
static drmModeConnector* main_monitor_connector = nullptr;
static int main_crtc_index = -1;
static int drm_fd = -1;

static bool current_blank_state = true;
static bool use_atomic = false;
static uint32_t mode_blob_id = 0;

static uint32_t primary_plane_id = 0;
static uint32_t conn_prop_crtc_id = 0;
static uint32_t crtc_prop_mode_id = 0;
static uint32_t crtc_prop_active = 0;

static uint32_t plane_prop_fb_id = 0;
static uint32_t plane_prop_crtc_id = 0;
static uint32_t plane_prop_src_x = 0;
static uint32_t plane_prop_src_y = 0;
static uint32_t plane_prop_src_w = 0;
static uint32_t plane_prop_src_h = 0;
static uint32_t plane_prop_crtc_x = 0;
static uint32_t plane_prop_crtc_y = 0;
static uint32_t plane_prop_crtc_w = 0;
static uint32_t plane_prop_crtc_h = 0;

static void drm_log(const char* fmt, ...) {
    char buf[256];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n <= 0) return;

    printf("minuitwrp_drm: %s", buf);
    fflush(stdout);

    int kfd = open("/dev/kmsg", O_WRONLY | O_CLOEXEC);
    if (kfd >= 0) {
        char kbuf[300];
        int kn = snprintf(kbuf, sizeof(kbuf), "<6>minuitwrp_drm: %s", buf);
        if (kn > 0) (void)write(kfd, kbuf, kn);
        close(kfd);
    }
}

static bool get_prop_id(uint32_t obj_id, uint32_t obj_type, const char* name,
                        uint32_t* out_id, uint64_t* out_val = nullptr) {
    drmModeObjectProperties* props = drmModeObjectGetProperties(drm_fd, obj_id, obj_type);
    if (!props) return false;

    bool found = false;
    for (uint32_t i = 0; i < props->count_props; i++) {
        drmModePropertyRes* prop = drmModeGetProperty(drm_fd, props->props[i]);
        if (!prop) continue;
        if (strcmp(prop->name, name) == 0) {
            if (out_id) *out_id = prop->prop_id;
            if (out_val) *out_val = props->prop_values[i];
            found = true;
            drmModeFreeProperty(prop);
            break;
        }
        drmModeFreeProperty(prop);
    }

    drmModeFreeObjectProperties(props);
    return found;
}

static bool find_primary_plane() {
    drmModePlaneRes* plane_res = drmModeGetPlaneResources(drm_fd);
    if (!plane_res) {
        drm_log("drmModeGetPlaneResources failed errno=%d (%s)\n", errno, strerror(errno));
        return false;
    }

    uint32_t fallback_plane_id = 0;
    uint32_t crtc_mask = (main_crtc_index >= 0) ? (1u << main_crtc_index) : 0;

    for (uint32_t i = 0; i < plane_res->count_planes; i++) {
        drmModePlane* plane = drmModeGetPlane(drm_fd, plane_res->planes[i]);
        if (!plane) continue;

        bool compat = (crtc_mask == 0) || (plane->possible_crtcs & crtc_mask);
        if (compat) {
            uint64_t type_val = 0;
            if (get_prop_id(plane->plane_id, DRM_MODE_OBJECT_PLANE, "type", nullptr, &type_val)) {
                if (type_val == DRM_PLANE_TYPE_PRIMARY) {
                    primary_plane_id = plane->plane_id;
                    drmModeFreePlane(plane);
                    break;
                }
            }
            if (!fallback_plane_id) fallback_plane_id = plane->plane_id;
        }
        drmModeFreePlane(plane);
    }

    drmModeFreePlaneResources(plane_res);

    if (!primary_plane_id) primary_plane_id = fallback_plane_id;
    if (!primary_plane_id) {
        drm_log("no compatible plane found for crtc_index=%d\n", main_crtc_index);
        return false;
    }

    bool ok = true;
    ok &= get_prop_id(main_monitor_connector->connector_id, DRM_MODE_OBJECT_CONNECTOR, "CRTC_ID", &conn_prop_crtc_id);
    ok &= get_prop_id(main_monitor_crtc->crtc_id, DRM_MODE_OBJECT_CRTC, "MODE_ID", &crtc_prop_mode_id);
    ok &= get_prop_id(main_monitor_crtc->crtc_id, DRM_MODE_OBJECT_CRTC, "ACTIVE", &crtc_prop_active);

    ok &= get_prop_id(primary_plane_id, DRM_MODE_OBJECT_PLANE, "FB_ID", &plane_prop_fb_id);
    ok &= get_prop_id(primary_plane_id, DRM_MODE_OBJECT_PLANE, "CRTC_ID", &plane_prop_crtc_id);
    ok &= get_prop_id(primary_plane_id, DRM_MODE_OBJECT_PLANE, "SRC_X", &plane_prop_src_x);
    ok &= get_prop_id(primary_plane_id, DRM_MODE_OBJECT_PLANE, "SRC_Y", &plane_prop_src_y);
    ok &= get_prop_id(primary_plane_id, DRM_MODE_OBJECT_PLANE, "SRC_W", &plane_prop_src_w);
    ok &= get_prop_id(primary_plane_id, DRM_MODE_OBJECT_PLANE, "SRC_H", &plane_prop_src_h);
    ok &= get_prop_id(primary_plane_id, DRM_MODE_OBJECT_PLANE, "CRTC_X", &plane_prop_crtc_x);
    ok &= get_prop_id(primary_plane_id, DRM_MODE_OBJECT_PLANE, "CRTC_Y", &plane_prop_crtc_y);
    ok &= get_prop_id(primary_plane_id, DRM_MODE_OBJECT_PLANE, "CRTC_W", &plane_prop_crtc_w);
    ok &= get_prop_id(primary_plane_id, DRM_MODE_OBJECT_PLANE, "CRTC_H", &plane_prop_crtc_h);

    if (!ok) {
        drm_log("missing required atomic properties on plane=%u\n", primary_plane_id);
        return false;
    }

    drm_log("atomic ready: conn=%u crtc=%u(idx=%d) plane=%u\n",
            main_monitor_connector->connector_id,
            main_monitor_crtc->crtc_id, main_crtc_index, primary_plane_id);
    return true;
}

static int atomic_add_plane_props(drmModeAtomicReqPtr req, const drm_surface* surface) {
    uint32_t fb_id = surface ? surface->fb_id : 0;
    uint32_t crtc_id = surface ? main_monitor_crtc->crtc_id : 0;
    uint32_t w = surface ? main_monitor_crtc->mode.hdisplay : 0;
    uint32_t h = surface ? main_monitor_crtc->mode.vdisplay : 0;

    int ret = 0;
    ret |= drmModeAtomicAddProperty(req, primary_plane_id, plane_prop_fb_id, fb_id);
    ret |= drmModeAtomicAddProperty(req, primary_plane_id, plane_prop_crtc_id, crtc_id);
    ret |= drmModeAtomicAddProperty(req, primary_plane_id, plane_prop_src_x, 0);
    ret |= drmModeAtomicAddProperty(req, primary_plane_id, plane_prop_src_y, 0);
    ret |= drmModeAtomicAddProperty(req, primary_plane_id, plane_prop_src_w, ((uint64_t)w) << 16);
    ret |= drmModeAtomicAddProperty(req, primary_plane_id, plane_prop_src_h, ((uint64_t)h) << 16);
    ret |= drmModeAtomicAddProperty(req, primary_plane_id, plane_prop_crtc_x, 0);
    ret |= drmModeAtomicAddProperty(req, primary_plane_id, plane_prop_crtc_y, 0);
    ret |= drmModeAtomicAddProperty(req, primary_plane_id, plane_prop_crtc_w, w);
    ret |= drmModeAtomicAddProperty(req, primary_plane_id, plane_prop_crtc_h, h);
    return (ret < 0) ? -EINVAL : 0;
}

static int atomic_commit_modeset(const drm_surface* surface, bool enable) {
    drmModeAtomicReqPtr req = drmModeAtomicAlloc();
    if (!req) return -ENOMEM;

    int ret = 0;
    if (enable && surface) {
        ret |= drmModeAtomicAddProperty(req, main_monitor_connector->connector_id,
                                        conn_prop_crtc_id, main_monitor_crtc->crtc_id);
        ret |= drmModeAtomicAddProperty(req, main_monitor_crtc->crtc_id,
                                        crtc_prop_mode_id, mode_blob_id);
        ret |= drmModeAtomicAddProperty(req, main_monitor_crtc->crtc_id,
                                        crtc_prop_active, 1);
        ret |= atomic_add_plane_props(req, surface);
    } else {
        ret |= atomic_add_plane_props(req, nullptr);
        ret |= drmModeAtomicAddProperty(req, main_monitor_connector->connector_id,
                                        conn_prop_crtc_id, 0);
        ret |= drmModeAtomicAddProperty(req, main_monitor_crtc->crtc_id,
                                        crtc_prop_mode_id, 0);
        ret |= drmModeAtomicAddProperty(req, main_monitor_crtc->crtc_id,
                                        crtc_prop_active, 0);
    }

    if (ret >= 0) {
        ret = drmModeAtomicCommit(drm_fd, req, DRM_MODE_ATOMIC_ALLOW_MODESET, nullptr);
    }
    drmModeAtomicFree(req);
    return ret;
}

static int atomic_commit_flip(const drm_surface* surface) {
    drmModeAtomicReqPtr req = drmModeAtomicAlloc();
    if (!req) return -ENOMEM;

    int ret = atomic_add_plane_props(req, surface);
    if (ret >= 0) {
        ret = drmModeAtomicCommit(drm_fd, req, 0, nullptr);
        if (ret) {
            ret = drmModeAtomicCommit(drm_fd, req, DRM_MODE_ATOMIC_ALLOW_MODESET, nullptr);
        }
    }
    drmModeAtomicFree(req);
    return ret;
}

static int drm_set_crtc(const drm_surface* surface) {
    uint32_t fb_id = surface ? surface->fb_id : 0;
    uint32_t* connectors = surface ? &main_monitor_connector->connector_id : nullptr;
    int connector_count = surface ? 1 : 0;
    drmModeModeInfo* mode = surface ? &main_monitor_crtc->mode : nullptr;

    return drmModeSetCrtc(drm_fd, main_monitor_crtc->crtc_id, fb_id, 0, 0,
                          connectors, connector_count, mode);
}

static void drm_blank(minui_backend* backend __unused, bool blank) {
    if (blank == current_blank_state) return;

    int ret = -1;
    if (use_atomic) {
        ret = atomic_commit_modeset(blank ? nullptr : drm_surfaces[current_buffer], !blank);
        if (ret) {
            drm_log("atomic blank(%d) failed ret=%d errno=%d (%s), trying SetCrtc\n",
                    blank, ret, errno, strerror(errno));
            ret = drm_set_crtc(blank ? nullptr : drm_surfaces[current_buffer]);
        }
    } else {
        ret = drm_set_crtc(blank ? nullptr : drm_surfaces[current_buffer]);
    }

    if (!ret) {
        current_blank_state = blank;
    } else {
        drm_log("drm_blank(%d) failed ret=%d errno=%d (%s)\n",
                blank, ret, errno, strerror(errno));
    }
}

static void drm_destroy_surface(drm_surface* surface) {
    if (!surface) return;

    if (surface->base.data) {
        munmap(surface->base.data, surface->base.row_bytes * surface->base.height);
    }
    if (surface->fb_id) {
        drmModeRmFB(drm_fd, surface->fb_id);
    }
    if (surface->handle) {
        drm_gem_close gem_close = {};
        gem_close.handle = surface->handle;
        drmIoctl(drm_fd, DRM_IOCTL_GEM_CLOSE, &gem_close);
    }
    free(surface);
}

static int drm_format_to_bpp(uint32_t format) {
    switch (format) {
        case DRM_FORMAT_ABGR8888:
        case DRM_FORMAT_BGRA8888:
        case DRM_FORMAT_RGBX8888:
        case DRM_FORMAT_RGBA8888:
        case DRM_FORMAT_BGRX8888:
        case DRM_FORMAT_XBGR8888:
        case DRM_FORMAT_ARGB8888:
        case DRM_FORMAT_XRGB8888:
            return 32;
        case DRM_FORMAT_RGB565:
            return 16;
        default:
            return 32;
    }
}

static drm_surface* drm_create_surface(int width, int height) {
    uint32_t format;
    __u32 base_format;

    drm_surface* surface = static_cast<drm_surface*>(calloc(1, sizeof(*surface)));
    if (!surface) return nullptr;

#if defined(RECOVERY_ABGR)
    format = DRM_FORMAT_RGBA8888;
    base_format = GGL_PIXEL_FORMAT_RGBA_8888;
#elif defined(RECOVERY_BGRA)
    format = DRM_FORMAT_ARGB8888;
    base_format = GGL_PIXEL_FORMAT_RGBA_8888;
#elif defined(RECOVERY_RGBA)
    format = DRM_FORMAT_ABGR8888;
    base_format = GGL_PIXEL_FORMAT_BGRA_8888;
#elif defined(RECOVERY_RGBX)
    format = DRM_FORMAT_XBGR8888;
    base_format = GGL_PIXEL_FORMAT_RGBA_8888;
#else
    format = DRM_FORMAT_RGB565;
    base_format = GGL_PIXEL_FORMAT_RGB_565;
#endif

    drm_mode_create_dumb create_dumb = {};
    create_dumb.height = height;
    create_dumb.width = width;
    create_dumb.bpp = drm_format_to_bpp(format);
    create_dumb.flags = 0;

    int ret = drmIoctl(drm_fd, DRM_IOCTL_MODE_CREATE_DUMB, &create_dumb);
    if (ret) {
        drm_log("CREATE_DUMB failed ret=%d errno=%d (%s)\n", ret, errno, strerror(errno));
        drm_destroy_surface(surface);
        return nullptr;
    }
    surface->handle = create_dumb.handle;

    uint32_t handles[4] = {surface->handle, 0, 0, 0};
    uint32_t pitches[4] = {create_dumb.pitch, 0, 0, 0};
    uint32_t offsets[4] = {0, 0, 0, 0};

    ret = drmModeAddFB2(drm_fd, width, height, format, handles, pitches, offsets, &surface->fb_id, 0);
    if (ret) {
        drm_log("drmModeAddFB2(0x%08x) failed ret=%d errno=%d (%s)\n",
                format, ret, errno, strerror(errno));
        drm_destroy_surface(surface);
        return nullptr;
    }

    drm_mode_map_dumb map_dumb = {};
    map_dumb.handle = create_dumb.handle;
    ret = drmIoctl(drm_fd, DRM_IOCTL_MODE_MAP_DUMB, &map_dumb);
    if (ret) {
        drm_log("MAP_DUMB failed ret=%d errno=%d (%s)\n", ret, errno, strerror(errno));
        drm_destroy_surface(surface);
        return nullptr;
    }

    surface->base.height = height;
    surface->base.width = width;
    surface->base.row_bytes = create_dumb.pitch;
    surface->base.pixel_bytes = create_dumb.bpp / 8;
    surface->base.format = base_format;
    surface->base.data = static_cast<unsigned char*>(
        mmap(nullptr, surface->base.height * surface->base.row_bytes,
             PROT_READ | PROT_WRITE, MAP_SHARED, drm_fd, map_dumb.offset));
    if (surface->base.data == MAP_FAILED) {
        surface->base.data = nullptr;
        drm_log("mmap failed errno=%d (%s)\n", errno, strerror(errno));
        drm_destroy_surface(surface);
        return nullptr;
    }

    memset(surface->base.data, 0, surface->base.height * surface->base.row_bytes);
    return surface;
}

static drmModeCrtc* find_crtc_for_connector(int fd, drmModeRes* resources,
                                            drmModeConnector* connector, int* out_index) {
    for (int i = 0; i < connector->count_encoders; i++) {
        drmModeEncoder* encoder = drmModeGetEncoder(fd, connector->encoders[i]);
        if (!encoder) continue;

        for (int j = 0; j < resources->count_crtcs; j++) {
            if (encoder->possible_crtcs & (1u << j)) {
                drmModeCrtc* crtc = drmModeGetCrtc(fd, resources->crtcs[j]);
                drmModeFreeEncoder(encoder);
                if (crtc) {
                    if (out_index) *out_index = j;
                    return crtc;
                }
            }
        }
        drmModeFreeEncoder(encoder);
    }
    return nullptr;
}

static drmModeConnector* find_used_connector_by_type(int fd, drmModeRes* resources, unsigned type) {
    for (int i = 0; i < resources->count_connectors; i++) {
        drmModeConnector* connector = drmModeGetConnector(fd, resources->connectors[i]);
        if (!connector) continue;
        if (connector->connector_type == type &&
            connector->connection == DRM_MODE_CONNECTED &&
            connector->count_modes > 0) {
            return connector;
        }
        drmModeFreeConnector(connector);
    }
    return nullptr;
}

static drmModeConnector* find_first_connected_connector(int fd, drmModeRes* resources) {
    for (int i = 0; i < resources->count_connectors; i++) {
        drmModeConnector* connector = drmModeGetConnector(fd, resources->connectors[i]);
        if (!connector) continue;
        if (connector->connection == DRM_MODE_CONNECTED && connector->count_modes > 0) {
            return connector;
        }
        drmModeFreeConnector(connector);
    }
    return nullptr;
}

static drmModeConnector* find_main_monitor(int fd, drmModeRes* resources, uint32_t* mode_index) {
    static const unsigned kConnectorPriority[] = {
        DRM_MODE_CONNECTOR_DSI,
        DRM_MODE_CONNECTOR_LVDS,
        DRM_MODE_CONNECTOR_eDP,
        DRM_MODE_CONNECTOR_VIRTUAL,
        DRM_MODE_CONNECTOR_HDMIA,
        DRM_MODE_CONNECTOR_HDMIB,
    };

    drmModeConnector* connector = nullptr;
    for (size_t i = 0; i < ARRAY_SIZE(kConnectorPriority); i++) {
        connector = find_used_connector_by_type(fd, resources, kConnectorPriority[i]);
        if (connector) break;
    }
    if (!connector) connector = find_first_connected_connector(fd, resources);
    if (!connector) return nullptr;

    *mode_index = 0;
    for (int m = 0; m < connector->count_modes; m++) {
        if (connector->modes[m].type & DRM_MODE_TYPE_PREFERRED) {
            *mode_index = m;
            break;
        }
    }
    return connector;
}

static void disable_non_main_crtcs(int fd, drmModeRes* resources, drmModeCrtc* main_crtc) {
    for (int i = 0; i < resources->count_connectors; i++) {
        drmModeConnector* connector = drmModeGetConnector(fd, resources->connectors[i]);
        if (!connector) continue;
        if (connector->connector_id == main_monitor_connector->connector_id) {
            drmModeFreeConnector(connector);
            continue;
        }
        drmModeCrtc* crtc = find_crtc_for_connector(fd, resources, connector, nullptr);
        if (crtc && crtc->crtc_id != main_crtc->crtc_id) {
            drmModeSetCrtc(fd, crtc->crtc_id, 0, 0, 0, nullptr, 0, nullptr);
        }
        if (crtc) drmModeFreeCrtc(crtc);
        drmModeFreeConnector(connector);
    }
}

static void page_flip_complete(int fd __unused, unsigned int sequence __unused,
                               unsigned int tv_sec __unused, unsigned int tv_usec __unused,
                               void* user_data) {
    *static_cast<bool*>(user_data) = false;
}

static void update_plane_fb() {
    if (use_atomic) {
        int ret = atomic_commit_flip(drm_surfaces[current_buffer]);
        if (!ret) return;
        drm_log("atomic flip failed ret=%d errno=%d (%s), falling back to SetCrtc\n",
                ret, errno, strerror(errno));
    }

    bool ongoing_flip = true;
    int ret = drmModePageFlip(drm_fd, main_monitor_crtc->crtc_id,
                              drm_surfaces[current_buffer]->fb_id,
                              DRM_MODE_PAGE_FLIP_EVENT, &ongoing_flip);
    if (ret) {
        (void)drm_set_crtc(drm_surfaces[current_buffer]);
        return;
    }

    // Bounded wait so a driver that swallows page-flip events can never freeze recovery.
    pollfd fds = {.fd = drm_fd, .events = POLLIN};
    ret = poll(&fds, 1, 100);
    if (ret > 0 && (fds.revents & POLLIN)) {
        drmEventContext evctx = {
            .version = DRM_EVENT_CONTEXT_VERSION,
            .page_flip_handler = page_flip_complete,
        };
        drmHandleEvent(drm_fd, &evctx);
    } else {
        (void)drm_set_crtc(drm_surfaces[current_buffer]);
    }
}

static GRSurface* drm_init(minui_backend* backend __unused) {
    drmModeRes* res = nullptr;

    for (int i = 0; i < DRM_MAX_MINOR; i++) {
        char* dev_name = nullptr;
        if (asprintf(&dev_name, DRM_DEV_NAME, DRM_DIR_NAME, i) < 0) continue;

        drm_fd = open(dev_name, O_RDWR | O_CLOEXEC, 0);
        if (drm_fd < 0) {
            free(dev_name);
            continue;
        }

        uint64_t cap = 0;
        if (drmGetCap(drm_fd, DRM_CAP_DUMB_BUFFER, &cap) || cap == 0) {
            free(dev_name);
            close(drm_fd);
            drm_fd = -1;
            continue;
        }

        res = drmModeGetResources(drm_fd);
        if (!res) {
            free(dev_name);
            close(drm_fd);
            drm_fd = -1;
            continue;
        }

        if (res->count_crtcs > 0 && res->count_connectors > 0) {
            drmModeConnector* probe = find_first_connected_connector(drm_fd, res);
            if (probe) {
                drmModeFreeConnector(probe);
                drm_log("opened %s\n", dev_name);
                free(dev_name);
                break;
            }
        }

        free(dev_name);
        drmModeFreeResources(res);
        close(drm_fd);
        drm_fd = -1;
        res = nullptr;
    }

    if (drm_fd < 0 || !res) {
        drm_log("cannot find/open a drm device\n");
        return nullptr;
    }

    int uni_ret = drmSetClientCap(drm_fd, DRM_CLIENT_CAP_UNIVERSAL_PLANES, 1);
    int ato_ret = drmSetClientCap(drm_fd, DRM_CLIENT_CAP_ATOMIC, 1);
    bool atomic_cap = (uni_ret == 0 && ato_ret == 0);
    drm_log("client caps: universal_planes=%d atomic=%d\n", uni_ret, ato_ret);

    uint32_t selected_mode = 0;
    main_monitor_connector = find_main_monitor(drm_fd, res, &selected_mode);
    if (!main_monitor_connector) {
        drm_log("main_monitor_connector not found\n");
        drmModeFreeResources(res);
        close(drm_fd);
        drm_fd = -1;
        return nullptr;
    }

    main_monitor_crtc = find_crtc_for_connector(drm_fd, res, main_monitor_connector, &main_crtc_index);
    if (!main_monitor_crtc) {
        drm_log("main_monitor_crtc not found\n");
        drmModeFreeConnector(main_monitor_connector);
        main_monitor_connector = nullptr;
        drmModeFreeResources(res);
        close(drm_fd);
        drm_fd = -1;
        return nullptr;
    }

    disable_non_main_crtcs(drm_fd, res, main_monitor_crtc);
    main_monitor_crtc->mode = main_monitor_connector->modes[selected_mode];
    int width = main_monitor_crtc->mode.hdisplay;
    int height = main_monitor_crtc->mode.vdisplay;
    drm_log("mode %dx%d@%u\n", width, height, main_monitor_crtc->mode.vrefresh);

    drmModeFreeResources(res);

    drm_surfaces[0] = drm_create_surface(width, height);
    drm_surfaces[1] = drm_create_surface(width, height);
    if (!drm_surfaces[0] || !drm_surfaces[1]) {
        drm_destroy_surface(drm_surfaces[0]);
        drm_destroy_surface(drm_surfaces[1]);
        drm_surfaces[0] = drm_surfaces[1] = nullptr;
        close(drm_fd);
        drm_fd = -1;
        return nullptr;
    }

    draw_buf = static_cast<GRSurface*>(malloc(sizeof(GRSurface)));
    if (!draw_buf) {
        drm_destroy_surface(drm_surfaces[0]);
        drm_destroy_surface(drm_surfaces[1]);
        drm_surfaces[0] = drm_surfaces[1] = nullptr;
        close(drm_fd);
        drm_fd = -1;
        return nullptr;
    }

    memcpy(draw_buf, &drm_surfaces[0]->base, sizeof(GRSurface));
    draw_buf->data = static_cast<unsigned char*>(calloc(draw_buf->height * draw_buf->row_bytes, 1));
    if (!draw_buf->data) {
        free(draw_buf);
        draw_buf = nullptr;
        drm_destroy_surface(drm_surfaces[0]);
        drm_destroy_surface(drm_surfaces[1]);
        drm_surfaces[0] = drm_surfaces[1] = nullptr;
        close(drm_fd);
        drm_fd = -1;
        return nullptr;
    }

    use_atomic = false;
    if (atomic_cap && find_primary_plane()) {
        if (drmModeCreatePropertyBlob(drm_fd, &main_monitor_crtc->mode,
                                      sizeof(main_monitor_crtc->mode), &mode_blob_id) == 0) {
            use_atomic = true;
        } else {
            drm_log("CreatePropertyBlob failed errno=%d (%s)\n", errno, strerror(errno));
        }
    }

    current_buffer = 0;
    current_blank_state = true;
    drm_blank(nullptr, false);
    if (current_blank_state && use_atomic) {
        drm_log("atomic enable failed, switching permanently to legacy SetCrtc\n");
        use_atomic = false;
        drm_blank(nullptr, false);
    }

    return draw_buf;
}

static GRSurface* drm_flip(minui_backend* backend __unused) {
    memcpy(drm_surfaces[current_buffer]->base.data,
           draw_buf->data, draw_buf->height * draw_buf->row_bytes);
    update_plane_fb();
    current_buffer = 1 - current_buffer;
    return draw_buf;
}

static void drm_exit(minui_backend* backend __unused) {
    drm_blank(nullptr, true);
    if (mode_blob_id && drm_fd >= 0) {
        drmModeDestroyPropertyBlob(drm_fd, mode_blob_id);
        mode_blob_id = 0;
    }
    drm_destroy_surface(drm_surfaces[0]);
    drm_destroy_surface(drm_surfaces[1]);
    drm_surfaces[0] = drm_surfaces[1] = nullptr;
    if (draw_buf) {
        free(draw_buf->data);
        free(draw_buf);
        draw_buf = nullptr;
    }
    if (main_monitor_crtc) {
        drmModeFreeCrtc(main_monitor_crtc);
        main_monitor_crtc = nullptr;
    }
    if (main_monitor_connector) {
        drmModeFreeConnector(main_monitor_connector);
        main_monitor_connector = nullptr;
    }
    if (drm_fd >= 0) {
        close(drm_fd);
        drm_fd = -1;
    }
}

static minui_backend drm_backend = {
    .init = drm_init,
    .flip = drm_flip,
    .blank = drm_blank,
    .exit = drm_exit,
};

minui_backend* open_drm() {
    return &drm_backend;
}
