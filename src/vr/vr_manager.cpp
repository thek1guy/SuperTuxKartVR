//
//  SuperTuxKart - a fun racing game with go-kart
//
//  This program is free software; you can redistribute it and/or
//  modify it under the terms of the GNU General Public License
//  as published by the Free Software Foundation; either version 3
//  of the License, or (at your option) any later version.
//
//  This program is distributed in the hope that it will be useful,
//  but WITHOUT ANY WARRANTY; without even the implied warranty of
//  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
//  GNU General Public License for more details.

#ifdef ENABLE_VR

#include "vr/vr_manager.hpp"

#include "config/user_config.hpp"
#include "graphics/camera/camera.hpp"
#include "graphics/central_settings.hpp"
#include "graphics/frame_buffer.hpp"
#include "graphics/glwrap.hpp"
#include "graphics/irr_driver.hpp"
#include "graphics/render_target.hpp"
#include "guiengine/engine.hpp"
#include "guiengine/modaldialog.hpp"
#include "guiengine/screen_keyboard.hpp"
#include "input/input.hpp"
#include "karts/abstract_kart.hpp"
#include "karts/controller/controller.hpp"
#include "modes/world.hpp"
#include "race/race_manager.hpp"
#include "states_screens/state_manager.hpp"
#include "tracks/track.hpp"
#include "utils/log.hpp"
#include "utils/vec3.hpp"

#include <ICameraSceneNode.h>
#include <IEventReceiver.h>
#include <IrrlichtDevice.h>
#include <ISceneManager.h>

#define XR_USE_GRAPHICS_API_VULKAN
#include <vulkan/vulkan.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <vector>

VRManager* VRManager::m_vr_manager = NULL;

// ----------------------------------------------------------------------------
struct VRManager::Impl
{
    XrInstance  instance   = XR_NULL_HANDLE;
    XrSystemId  system_id  = XR_NULL_SYSTEM_ID;
    VkInstance  vk_instance = VK_NULL_HANDLE;
    VkPhysicalDevice vk_phys = VK_NULL_HANDLE;
    VkDevice    vk_device  = VK_NULL_HANDLE;
    uint32_t    queue_family = 0;
    XrSession   session    = XR_NULL_HANDLE;
    XrSpace     local_space = XR_NULL_HANDLE;
    XrSpace     hand_space[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
    XrSpace     aim_space[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
    XrPath      hand_path[2] = {XR_NULL_PATH, XR_NULL_PATH};
    XrActionSet action_set = XR_NULL_HANDLE;
    XrAction act_aim = XR_NULL_HANDLE;
    XrAction act_pose = XR_NULL_HANDLE, act_trigger = XR_NULL_HANDLE,
             act_squeeze = XR_NULL_HANDLE, act_primary = XR_NULL_HANDLE,
             act_second = XR_NULL_HANDLE, act_stick = XR_NULL_HANDLE,
             act_menu = XR_NULL_HANDLE;

    XrSessionState state = XR_SESSION_STATE_UNKNOWN;
    bool running = false;
    bool dead    = false;

    // ---- Rendering ----
    struct Eye
    {
        XrSwapchain swapchain = XR_NULL_HANDLE;
        std::vector<VkImage> images;
        uint32_t width = 0, height = 0;
        std::unique_ptr<RenderTarget> target;
    };
    Eye eyes[3];     // left, right, and the flat picture of HUD and menus
    VkQueue         queue = VK_NULL_HANDLE;
    VkCommandPool   pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence         fence = VK_NULL_HANDLE;
    VkBuffer        staging = VK_NULL_HANDLE;
    VkDeviceMemory  staging_mem = VK_NULL_HANDLE;
    uint8_t*        staging_ptr = NULL;
    std::vector<uint8_t> scratch;
    // ---- Diagnostics, printed every two seconds ----
    int    stat_frames = 0, stat_rendered = 0;
    double stat_render_ms = 0, stat_frame_ms = 0;
    const char* last_fail = "none";
    const char* gate = "not run";
    const char* gui_gate = "no capture yet";
    bool   no_render = false;
    std::chrono::steady_clock::time_point stat_time =
        std::chrono::steady_clock::now();

    float kart_speed = 0, kart_accel = 0;
    bool  kart_brake = false, kart_look_back = false;
    int   world_phase = -1;
    int   cam_mode = -1;
    int   kart_anim = 0, kart_ground = 0;
    float kart_vz = 0, kart_x = 0, kart_z = 0;
    bool wheel_visible = false;   // the wheel is grabbed, draw it
    bool render_tried = false;
    bool render_ready = false;
    bool logged_first_frame = false;

    // The head pose that counts as "sitting in the seat". Set at the first
    // rendered frame and again whenever the player recentres.
    bool  have_ref = false;
    bool  want_recenter = false;
    bool  prev_recenter = false;
    float ref_pos[3] = {0, 0, 0};
    float ref_yaw = 0;
    float world_scale = 1.0f;
    float wheel_tilt = 0.45f;       // radians the wheel leans, top away

    // ---- HUD and menus: STK's 2D GUI is captured into a texture and shown
    // as a flat quad layer in front of the player. ----
    static const int GUI_W = 1280, GUI_H = 720;
    unsigned gui_fbo = 0, gui_tex = 0, gui_small_fbo = 0, gui_small_tex = 0;
    int  gui_src_w = 0, gui_src_h = 0;
    int  gui_prev_fb = 0;
    bool gui_capturing = false, gui_valid = false, gui_gl_failed = false;
    bool gui_redirected = false;
    int  gui_lit = 0, gui_dump_counter = 0;
    std::vector<uint8_t> gui_pixels, gui_draw;
    bool menu_placed = false, was_menu = false, menu_relocate = false;
    float menu_pos[3] = {0, 0, 0};
    float menu_yaw = 0;
    bool  ptr_valid = false;
    float ptr_u = 0, ptr_v = 0;
    bool  ptr_down = false, prev_back = false;
    int   ptr_x = -1, ptr_y = -1;

    VRSteering steering;
    VRDriveOutput last_out = {};
    // Last value sent per game action, to only send changes. -1 = unknown.
    int  sent[PA_COUNT];
    const void* sent_controller = NULL;
    bool last_pause = false;
    bool prev_menu_recenter = false;

    XrPath path(const char* s) const
    {
        XrPath p = XR_NULL_PATH;
        xrStringToPath(instance, s, &p);
        return p;
    }
    bool check(XrResult r, const char* what)
    {
        if (XR_SUCCEEDED(r))
            return true;
        char buf[XR_MAX_RESULT_STRING_SIZE] = "?";
        if (instance != XR_NULL_HANDLE)
            xrResultToString(instance, r, buf);
        Log::error("VR", "%s failed: %s", what, buf);
        return false;
    }
    void shutdown();

    bool initRender();
    bool renderEyes(XrTime display_time, XrCompositionLayerProjectionView out[2]);
    bool uploadEye(int eye, const uint8_t* pixels_bottom_up);

    bool inMenu() const;
    bool locateHead(XrTime t, float pos[3], float& yaw);
    bool prepareGui(XrTime t, const XrPosef hand_pose[2], const bool hand_ok[2],
                    XrCompositionLayerQuad& layer);
    void pointerEvents(const VRHandState& right, bool menu);
};   // Impl

#define XR_TRY(call)                                              \
    do { if (!m_impl->check((call), #call)) return false; } while (0)

// ----------------------------------------------------------------------------
void VRManager::Impl::shutdown()
{
    if (vk_device != VK_NULL_HANDLE)
        vkDeviceWaitIdle(vk_device);
    for (int i = 0; i < 3; i++)
    {
        eyes[i].target.reset();
        if (eyes[i].swapchain != XR_NULL_HANDLE)
            xrDestroySwapchain(eyes[i].swapchain);
    }
    if (vk_device != VK_NULL_HANDLE)
    {
        if (fence != VK_NULL_HANDLE) vkDestroyFence(vk_device, fence, NULL);
        if (staging_ptr) vkUnmapMemory(vk_device, staging_mem);
        if (staging != VK_NULL_HANDLE) vkDestroyBuffer(vk_device, staging, NULL);
        if (staging_mem != VK_NULL_HANDLE)
            vkFreeMemory(vk_device, staging_mem, NULL);
        if (pool != VK_NULL_HANDLE)
            vkDestroyCommandPool(vk_device, pool, NULL);
    }
    for (int i = 0; i < 2; i++)
    {
        if (hand_space[i] != XR_NULL_HANDLE) xrDestroySpace(hand_space[i]);
        if (aim_space[i] != XR_NULL_HANDLE) xrDestroySpace(aim_space[i]);
    }
    if (local_space != XR_NULL_HANDLE) xrDestroySpace(local_space);
    if (action_set != XR_NULL_HANDLE) xrDestroyActionSet(action_set);
    if (session != XR_NULL_HANDLE) xrDestroySession(session);
    if (instance != XR_NULL_HANDLE) xrDestroyInstance(instance);
    if (vk_device != VK_NULL_HANDLE) vkDestroyDevice(vk_device, NULL);
    if (vk_instance != VK_NULL_HANDLE) vkDestroyInstance(vk_instance, NULL);
    instance = XR_NULL_HANDLE;
    session = XR_NULL_HANDLE;
    vk_device = VK_NULL_HANDLE;
    vk_instance = VK_NULL_HANDLE;
}   // shutdown

// ----------------------------------------------------------------------------
bool VRManager::create()
{
    if (m_vr_manager)
        return true;
    VRManager* m = new VRManager();
    if (!m->init())
    {
        Log::error("VR", "Could not start OpenXR, continuing without VR.");
        delete m;
        return false;
    }
    m_vr_manager = m;
    // The VR view sits at the driver's head, so the kart body must not be in
    // the way. This is also saved to the config, like pressing F8.
    UserConfigParams::m_camera_first_person = true;
    // The kart body stays visible by default (hiding it breaks driving, found
    // by testing). STK_VR_HIDE_KART=1 hides it like before.
    UserConfigParams::m_camera_first_person_hide_kart =
        std::getenv("STK_VR_HIDE_KART") != NULL;
    return true;
}   // create

// ----------------------------------------------------------------------------
void VRManager::destroy()
{
    delete m_vr_manager;
    m_vr_manager = NULL;
}   // destroy

// ----------------------------------------------------------------------------
VRManager::VRManager()
{
    m_impl = new Impl();
    for (int i = 0; i < PA_COUNT; i++)
        m_impl->sent[i] = -1;
}   // VRManager

// ----------------------------------------------------------------------------
VRManager::~VRManager()
{
    if (m_impl->running)
    {
        xrRequestExitSession(m_impl->session);
        xrEndSession(m_impl->session);
    }
    m_impl->shutdown();
    delete m_impl;
}   // ~VRManager

// ----------------------------------------------------------------------------
bool VRManager::isFocused() const
{
    return m_impl->state == XR_SESSION_STATE_FOCUSED;
}   // isFocused

// ----------------------------------------------------------------------------
bool VRManager::init()
{
    Impl& s = *m_impl;

    uint32_t ext_count = 0;
    XR_TRY(xrEnumerateInstanceExtensionProperties(NULL, 0, &ext_count, NULL));
    std::vector<XrExtensionProperties> exts(ext_count,
                                    {XR_TYPE_EXTENSION_PROPERTIES});
    XR_TRY(xrEnumerateInstanceExtensionProperties(NULL, ext_count, &ext_count,
                                                  exts.data()));
    auto has = [&](const char* name) {
        for (const auto& e : exts)
            if (std::strcmp(e.extensionName, name) == 0)
                return true;
        return false;
    };
    if (!has(XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME))
    {
        Log::error("VR", "The OpenXR runtime has no %s.",
                   XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME);
        return false;
    }
    std::vector<const char*> enabled = {XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME};
    const bool touch_plus = has(XR_META_TOUCH_CONTROLLER_PLUS_EXTENSION_NAME);
    if (touch_plus)
        enabled.push_back(XR_META_TOUCH_CONTROLLER_PLUS_EXTENSION_NAME);

    XrInstanceCreateInfo ici = {XR_TYPE_INSTANCE_CREATE_INFO};
    std::strncpy(ici.applicationInfo.applicationName, "SuperTuxKart",
                 XR_MAX_APPLICATION_NAME_SIZE - 1);
    ici.applicationInfo.applicationVersion = 1;
    std::strncpy(ici.applicationInfo.engineName, "STK",
                 XR_MAX_ENGINE_NAME_SIZE - 1);
    ici.applicationInfo.apiVersion = XR_CURRENT_API_VERSION;
    ici.enabledExtensionCount = (uint32_t)enabled.size();
    ici.enabledExtensionNames = enabled.data();
    XR_TRY(xrCreateInstance(&ici, &s.instance));

    XrInstanceProperties ip = {XR_TYPE_INSTANCE_PROPERTIES};
    XR_TRY(xrGetInstanceProperties(s.instance, &ip));
    Log::info("VR", "OpenXR runtime: %s", ip.runtimeName);

    XrSystemGetInfo sgi = {XR_TYPE_SYSTEM_GET_INFO};
    sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XR_TRY(xrGetSystem(s.instance, &sgi, &s.system_id));
    XrSystemProperties sp = {XR_TYPE_SYSTEM_PROPERTIES};
    XR_TRY(xrGetSystemProperties(s.instance, s.system_id, &sp));
    Log::info("VR", "Headset: %s", sp.systemName);

    // Vulkan, created through the runtime. Only used to open the session in
    // this step; the real renderer comes later.
    PFN_xrGetVulkanGraphicsRequirements2KHR getReqs = NULL;
    PFN_xrCreateVulkanInstanceKHR createVkInstance = NULL;
    PFN_xrGetVulkanGraphicsDevice2KHR getVkDevice = NULL;
    PFN_xrCreateVulkanDeviceKHR createVkDevice = NULL;
    XR_TRY(xrGetInstanceProcAddr(s.instance,
        "xrGetVulkanGraphicsRequirements2KHR", (PFN_xrVoidFunction*)&getReqs));
    XR_TRY(xrGetInstanceProcAddr(s.instance, "xrCreateVulkanInstanceKHR",
        (PFN_xrVoidFunction*)&createVkInstance));
    XR_TRY(xrGetInstanceProcAddr(s.instance, "xrGetVulkanGraphicsDevice2KHR",
        (PFN_xrVoidFunction*)&getVkDevice));
    XR_TRY(xrGetInstanceProcAddr(s.instance, "xrCreateVulkanDeviceKHR",
        (PFN_xrVoidFunction*)&createVkDevice));

    XrGraphicsRequirementsVulkan2KHR reqs =
        {XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR};
    XR_TRY(getReqs(s.instance, s.system_id, &reqs));

    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "SuperTuxKart";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo vici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    vici.pApplicationInfo = &app;
    XrVulkanInstanceCreateInfoKHR xvici =
        {XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR};
    xvici.systemId = s.system_id;
    xvici.pfnGetInstanceProcAddr = &vkGetInstanceProcAddr;
    xvici.vulkanCreateInfo = &vici;
    VkResult vk_result = VK_SUCCESS;
    XR_TRY(createVkInstance(s.instance, &xvici, &s.vk_instance, &vk_result));
    if (vk_result != VK_SUCCESS)
    {
        Log::error("VR", "Vulkan instance creation failed (%d)", (int)vk_result);
        return false;
    }

    XrVulkanGraphicsDeviceGetInfoKHR xdgi =
        {XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR};
    xdgi.systemId = s.system_id;
    xdgi.vulkanInstance = s.vk_instance;
    XR_TRY(getVkDevice(s.instance, &xdgi, &s.vk_phys));

    uint32_t qf_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(s.vk_phys, &qf_count, NULL);
    std::vector<VkQueueFamilyProperties> qfs(qf_count);
    vkGetPhysicalDeviceQueueFamilyProperties(s.vk_phys, &qf_count, qfs.data());
    bool found = false;
    for (uint32_t i = 0; i < qf_count && !found; i++)
        if (qfs[i].queueFlags & VK_QUEUE_GRAPHICS_BIT)
        {
            s.queue_family = i;
            found = true;
        }
    if (!found)
    {
        Log::error("VR", "No graphics queue on the headset GPU.");
        return false;
    }
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo dqci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    dqci.queueFamilyIndex = s.queue_family;
    dqci.queueCount = 1;
    dqci.pQueuePriorities = &priority;
    VkDeviceCreateInfo vdci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    vdci.queueCreateInfoCount = 1;
    vdci.pQueueCreateInfos = &dqci;
    XrVulkanDeviceCreateInfoKHR xvdci = {XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR};
    xvdci.systemId = s.system_id;
    xvdci.pfnGetInstanceProcAddr = &vkGetInstanceProcAddr;
    xvdci.vulkanPhysicalDevice = s.vk_phys;
    xvdci.vulkanCreateInfo = &vdci;
    XR_TRY(createVkDevice(s.instance, &xvdci, &s.vk_device, &vk_result));
    if (vk_result != VK_SUCCESS)
    {
        Log::error("VR", "Vulkan device creation failed (%d)", (int)vk_result);
        return false;
    }

    XrGraphicsBindingVulkan2KHR binding = {XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR};
    binding.instance = s.vk_instance;
    binding.physicalDevice = s.vk_phys;
    binding.device = s.vk_device;
    binding.queueFamilyIndex = s.queue_family;
    binding.queueIndex = 0;
    XrSessionCreateInfo sci = {XR_TYPE_SESSION_CREATE_INFO};
    sci.next = &binding;
    sci.systemId = s.system_id;
    XR_TRY(xrCreateSession(s.instance, &sci, &s.session));

    XrReferenceSpaceCreateInfo rsci = {XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    rsci.poseInReferenceSpace.orientation.w = 1.0f;
    XR_TRY(xrCreateReferenceSpace(s.session, &rsci, &s.local_space));

    // Actions.
    s.hand_path[0] = s.path("/user/hand/left");
    s.hand_path[1] = s.path("/user/hand/right");
    XrActionSetCreateInfo asci = {XR_TYPE_ACTION_SET_CREATE_INFO};
    std::strcpy(asci.actionSetName, "drive");
    std::strcpy(asci.localizedActionSetName, "Driving");
    XR_TRY(xrCreateActionSet(s.instance, &asci, &s.action_set));

    bool ok = true;
    auto makeAction = [&](XrAction& out, const char* name,
                          const char* localized, XrActionType type) {
        XrActionCreateInfo aci = {XR_TYPE_ACTION_CREATE_INFO};
        aci.actionType = type;
        std::strcpy(aci.actionName, name);
        std::strcpy(aci.localizedActionName, localized);
        aci.countSubactionPaths = 2;
        aci.subactionPaths = s.hand_path;
        ok = ok && s.check(xrCreateAction(s.action_set, &aci, &out), name);
    };
    makeAction(s.act_pose, "grip_pose", "Grip pose", XR_ACTION_TYPE_POSE_INPUT);
    makeAction(s.act_aim, "aim_pose", "Aim pose", XR_ACTION_TYPE_POSE_INPUT);
    makeAction(s.act_trigger, "trigger", "Trigger", XR_ACTION_TYPE_FLOAT_INPUT);
    makeAction(s.act_squeeze, "squeeze", "Grip", XR_ACTION_TYPE_FLOAT_INPUT);
    makeAction(s.act_primary, "primary", "A or X",
               XR_ACTION_TYPE_BOOLEAN_INPUT);
    makeAction(s.act_second, "secondary", "B or Y",
               XR_ACTION_TYPE_BOOLEAN_INPUT);
    makeAction(s.act_stick, "stick_click", "Thumbstick click",
               XR_ACTION_TYPE_BOOLEAN_INPUT);
    makeAction(s.act_menu, "menu", "Menu", XR_ACTION_TYPE_BOOLEAN_INPUT);
    if (!ok)
        return false;

    auto suggest = [&](const char* profile) {
        struct B { XrAction a; const char* p; };
        const B list[] = {
            {s.act_pose,    "/user/hand/left/input/grip/pose"},
            {s.act_pose,    "/user/hand/right/input/grip/pose"},
            {s.act_aim,     "/user/hand/left/input/aim/pose"},
            {s.act_aim,     "/user/hand/right/input/aim/pose"},
            {s.act_trigger, "/user/hand/left/input/trigger/value"},
            {s.act_trigger, "/user/hand/right/input/trigger/value"},
            {s.act_squeeze, "/user/hand/left/input/squeeze/value"},
            {s.act_squeeze, "/user/hand/right/input/squeeze/value"},
            {s.act_primary, "/user/hand/left/input/x/click"},
            {s.act_primary, "/user/hand/right/input/a/click"},
            {s.act_second,  "/user/hand/left/input/y/click"},
            {s.act_second,  "/user/hand/right/input/b/click"},
            {s.act_stick,   "/user/hand/left/input/thumbstick/click"},
            {s.act_stick,   "/user/hand/right/input/thumbstick/click"},
            {s.act_menu,    "/user/hand/left/input/menu/click"},
        };
        std::vector<XrActionSuggestedBinding> sb;
        for (const B& b : list)
            sb.push_back({b.a, s.path(b.p)});
        XrInteractionProfileSuggestedBinding isb =
            {XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        isb.interactionProfile = s.path(profile);
        isb.suggestedBindings = sb.data();
        isb.countSuggestedBindings = (uint32_t)sb.size();
        return XR_SUCCEEDED(xrSuggestInteractionProfileBindings(s.instance,
                                                                &isb));
    };
    bool any = suggest("/interaction_profiles/oculus/touch_controller");
    if (touch_plus)
        any |= suggest("/interaction_profiles/meta/touch_controller_plus");
    if (!any)
    {
        Log::error("VR", "The runtime accepted no controller profile.");
        return false;
    }

    XrSessionActionSetsAttachInfo attach =
        {XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attach.countActionSets = 1;
    attach.actionSets = &s.action_set;
    XR_TRY(xrAttachSessionActionSets(s.session, &attach));

    for (int i = 0; i < 2; i++)
    {
        XrActionSpaceCreateInfo asi = {XR_TYPE_ACTION_SPACE_CREATE_INFO};
        asi.action = s.act_pose;
        asi.subactionPath = s.hand_path[i];
        asi.poseInActionSpace.orientation.w = 1.0f;
        XR_TRY(xrCreateActionSpace(s.session, &asi, &s.hand_space[i]));
        asi.action = s.act_aim;
        XR_TRY(xrCreateActionSpace(s.session, &asi, &s.aim_space[i]));
    }
    Log::info("VR", "OpenXR session created, waiting for the headset.");
    return true;
}   // init


// ----------------------------------------------------------------------------
namespace
{
    struct V3 { float x, y, z; };

    V3 rotateByQuat(const XrQuaternionf& q, const V3& v)
    {
        // v' = v + w*t + cross(q.xyz, t), with t = 2*cross(q.xyz, v)
        const V3 t = {2.0f * (q.y * v.z - q.z * v.y),
                      2.0f * (q.z * v.x - q.x * v.z),
                      2.0f * (q.x * v.y - q.y * v.x)};
        return {v.x + q.w * t.x + (q.y * t.z - q.z * t.y),
                v.y + q.w * t.y + (q.z * t.x - q.x * t.z),
                v.z + q.w * t.z + (q.x * t.y - q.y * t.x)};
    }

    /** Rotation about +Y by beta (right handed). */
    V3 rotateY(const V3& v, float beta)
    {
        const float c = std::cos(beta), s = std::sin(beta);
        return {v.x * c + v.z * s, v.y, -v.x * s + v.z * c};
    }

    /** OpenXR is right handed with -Z forward, STK is left handed with +Z
     *  forward: mirror the Z axis. */
    Vec3 toStk(const V3& v) { return Vec3(v.x, v.y, -v.z); }
}   // anonymous namespace


// ----------------------------------------------------------------------------
namespace
{
    struct Seg { float x0, y0, x1, y1; };

    /** Stamps a filled disc into an RGBA8 image (row 0 is the bottom row). */
    void stampDisc(uint8_t* px, int w, int h, float cx, float cy, float rad,
                   const uint8_t rgb[3])
    {
        const int x0 = std::max(0, (int)std::floor(cx - rad));
        const int x1 = std::min(w - 1, (int)std::ceil(cx + rad));
        const int y0 = std::max(0, (int)std::floor(cy - rad));
        const int y1 = std::min(h - 1, (int)std::ceil(cy + rad));
        for (int y = y0; y <= y1; y++)
            for (int x = x0; x <= x1; x++)
            {
                const float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
                if (dx * dx + dy * dy > rad * rad)
                    continue;
                uint8_t* p = px + ((size_t)y * w + x) * 4;
                p[0] = rgb[0]; p[1] = rgb[1]; p[2] = rgb[2]; p[3] = 255;
            }
    }

    void drawSegs(uint8_t* px, int w, int h, const std::vector<Seg>& segs,
                  float rad, const uint8_t rgb[3])
    {
        for (const Seg& s : segs)
        {
            const float len = std::hypot(s.x1 - s.x0, s.y1 - s.y0);
            const int steps = std::max(1, (int)(len / std::max(1.0f, rad * 0.5f)));
            for (int i = 0; i <= steps; i++)
            {
                const float t = (float)i / steps;
                stampDisc(px, w, h, s.x0 + (s.x1 - s.x0) * t,
                          s.y0 + (s.y1 - s.y0) * t, rad, rgb);
            }
        }
    }

    /** Draws a steering wheel into an eye image, exactly where the player's
     *  hands hold it. The hands sit on the rim, the ring turns with them. */
    void drawWheelOverlay(uint8_t* px, int w, int h, const XrPosef& pose,
                          const XrFovf& fov, const V3& left, const V3& right,
                          const V3& seat_right, const V3& seat_fwd,
                          float tilt)
    {
        const V3 c = {(left.x + right.x) * 0.5f, (left.y + right.y) * 0.5f,
                      (left.z + right.z) * 0.5f};
        const float dx = right.x - left.x, dy = right.y - left.y,
                    dz = right.z - left.z;
        const float dh = std::sqrt(dx * dx + dz * dz);
        if (dh < 1e-3f)
            return;
        // The wheel is anchored to the seat, not to the hands, so it cannot
        // flip when the hands twist. It leans like a car wheel: the top
        // is tilted away from the driver.
        const V3 hx = seat_right;
        const float ct = std::cos(tilt), st = std::sin(tilt);
        const V3 up = {seat_fwd.x * st, ct, seat_fwd.z * st};
        const float alpha = std::atan2(dy, dh);        // hand angle
        const float radius = std::max(0.08f, std::min(0.25f,
                          0.5f * std::sqrt(dh * dh + dy * dy)));

        const XrQuaternionf inv = {-pose.orientation.x, -pose.orientation.y,
                                   -pose.orientation.z, pose.orientation.w};
        const float tl = std::tan(fov.angleLeft),  tr = std::tan(fov.angleRight);
        const float tu = std::tan(fov.angleUp),    td = std::tan(fov.angleDown);
        auto project = [&](const V3& p, float& ox, float& oy) {
            const V3 q = rotateByQuat(inv, {p.x - pose.position.x,
                                            p.y - pose.position.y,
                                            p.z - pose.position.z});
            if (q.z > -0.05f)
                return false;
            const float tx = q.x / -q.z, ty = q.y / -q.z;
            ox = (tx - tl) / (tr - tl) * w;
            oy = h - 1 - (tu - ty) / (tu - td) * h;     // bottom-up rows
            return true;
        };
        auto ringPoint = [&](float phi, float r) {
            const float cp = std::cos(phi) * r, sp = std::sin(phi) * r;
            return V3{c.x + hx.x * cp + up.x * sp, c.y + up.y * sp,
                      c.z + hx.z * cp + up.z * sp};
        };

        std::vector<Seg> segs;
        const int N = 48;
        float px0, py0, px1, py1;
        bool have_prev = false;
        for (int i = 0; i <= N; i++)
        {
            const float phi = alpha + 2.0f * 3.14159265f * i / N;
            const bool ok = project(ringPoint(phi, radius), px1, py1);
            if (ok && have_prev)
                segs.push_back({px0, py0, px1, py1});
            px0 = px1; py0 = py1; have_prev = ok;
        }
        float cx, cy;
        if (!project(c, cx, cy))
            return;
        for (int k = 0; k < 3; k++)
        {
            const float phi = alpha + 1.5707963f + k * 2.0943951f;
            if (project(ringPoint(phi, radius), px1, py1))
                segs.push_back({cx, cy, px1, py1});
        }
        if (segs.empty())
            return;

        // Rim thickness in pixels follows the wheel's apparent size.
        float rx, ry;
        float rim = 3.0f;
        if (project(ringPoint(alpha, radius), rx, ry))
            rim = std::max(2.5f, 0.07f * std::hypot(rx - cx, ry - cy));

        static const uint8_t edge[3] = {235, 235, 235};
        static const uint8_t body[3] = {30, 30, 34};
        drawSegs(px, w, h, segs, rim + 1.5f, edge);
        drawSegs(px, w, h, segs, rim, body);
        stampDisc(px, w, h, cx, cy, rim * 1.6f + 1.5f, edge);
        stampDisc(px, w, h, cx, cy, rim * 1.6f, body);
    }
}   // anonymous namespace

// ----------------------------------------------------------------------------
bool VRManager::Impl::initRender()
{
    render_tried = true;
    if (!CVS->isGLSL())
    {
        Log::error("VR", "VR rendering needs the OpenGL shader renderer.");
        return false;
    }
#ifdef USE_GLES2
    Log::error("VR", "VR rendering is not supported on GLES builds.");
    return false;
#else
    uint32_t n = 0;
    xrEnumerateViewConfigurationViews(instance, system_id,
        XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 0, &n, NULL);
    if (n != 2)
    {
        Log::error("VR", "Expected 2 views, the runtime reports %u.", n);
        return false;
    }
    XrViewConfigurationView cv[2] = {{XR_TYPE_VIEW_CONFIGURATION_VIEW},
                                     {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
    if (!check(xrEnumerateViewConfigurationViews(instance, system_id,
            XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO, 2, &n, cv),
            "xrEnumerateViewConfigurationViews"))
        return false;

    float scale = 0.75f;
    if (const char* e = std::getenv("STK_VR_SCALE"))
        scale = std::max(0.2f, std::min(2.0f, (float)std::atof(e)));
    if (const char* e = std::getenv("STK_VR_WHEEL_TILT"))
        wheel_tilt = std::max(-1.2f, std::min(1.2f,
                              (float)std::atof(e) * 3.14159265f / 180.0f));
    if (const char* e = std::getenv("STK_VR_WORLD_SCALE"))
        world_scale = std::max(0.1f, std::min(10.0f, (float)std::atof(e)));

    uint32_t fcount = 0;
    xrEnumerateSwapchainFormats(session, 0, &fcount, NULL);
    std::vector<int64_t> formats(fcount);
    xrEnumerateSwapchainFormats(session, fcount, &fcount, formats.data());
    int64_t format = 0;
    for (int64_t f : formats)
        if (f == VK_FORMAT_R8G8B8A8_SRGB) { format = f; break; }
    if (!format)
        for (int64_t f : formats)
            if (f == VK_FORMAT_R8G8B8A8_UNORM) { format = f; break; }
    if (!format)
    {
        Log::error("VR", "The runtime offers no RGBA8 swapchain format.");
        return false;
    }

    vkGetDeviceQueue(vk_device, queue_family, 0, &queue);
    VkCommandPoolCreateInfo pci = {VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = queue_family;
    if (vkCreateCommandPool(vk_device, &pci, NULL, &pool) != VK_SUCCESS)
        return false;
    VkCommandBufferAllocateInfo cai =
        {VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cai.commandPool = pool;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = 1;
    if (vkAllocateCommandBuffers(vk_device, &cai, &cmd) != VK_SUCCESS)
        return false;
    VkFenceCreateInfo fci = {VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    if (vkCreateFence(vk_device, &fci, NULL, &fence) != VK_SUCCESS)
        return false;

    uint32_t max_bytes = 0;
    for (int i = 0; i < 3; i++)
    {
        Eye& e = eyes[i];
        if (i == 2)
        {
            e.width = GUI_W;
            e.height = GUI_H;
        }
        else
        {
            e.width  = std::max(16u, (uint32_t)(cv[i].recommendedImageRectWidth * scale));
            e.height = std::max(16u, (uint32_t)(cv[i].recommendedImageRectHeight * scale));
        }
        max_bytes = std::max(max_bytes, e.width * e.height * 4);

        XrSwapchainCreateInfo sci = {XR_TYPE_SWAPCHAIN_CREATE_INFO};
        sci.usageFlags = XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT |
                         XR_SWAPCHAIN_USAGE_SAMPLED_BIT |
                         XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT;
        sci.format = format;
        sci.sampleCount = 1;
        sci.width = e.width;
        sci.height = e.height;
        sci.faceCount = 1;
        sci.arraySize = 1;
        sci.mipCount = 1;
        if (!check(xrCreateSwapchain(session, &sci, &e.swapchain),
                   "xrCreateSwapchain"))
            return false;
        uint32_t count = 0;
        xrEnumerateSwapchainImages(e.swapchain, 0, &count, NULL);
        std::vector<XrSwapchainImageVulkan2KHR> imgs(count,
            {XR_TYPE_SWAPCHAIN_IMAGE_VULKAN2_KHR});
        if (!check(xrEnumerateSwapchainImages(e.swapchain, count, &count,
                (XrSwapchainImageBaseHeader*)imgs.data()),
                "xrEnumerateSwapchainImages"))
            return false;
        for (const auto& im : imgs)
            e.images.push_back(im.image);

        if (i < 2)
            e.target = irr_driver->createRenderTarget(
                irr::core::dimension2du(e.width, e.height),
                i == 0 ? "vr_left_eye" : "vr_right_eye");
    }

    // Staging buffer, host visible, filled from the GL read-back.
    VkBufferCreateInfo bci = {VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bci.size = max_bytes;
    bci.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
    bci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    if (vkCreateBuffer(vk_device, &bci, NULL, &staging) != VK_SUCCESS)
        return false;
    VkMemoryRequirements mr;
    vkGetBufferMemoryRequirements(vk_device, staging, &mr);
    VkPhysicalDeviceMemoryProperties mp;
    vkGetPhysicalDeviceMemoryProperties(vk_phys, &mp);
    uint32_t type = UINT32_MAX;
    const VkMemoryPropertyFlags want = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                       VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (uint32_t i = 0; i < mp.memoryTypeCount; i++)
        if ((mr.memoryTypeBits & (1u << i)) &&
            (mp.memoryTypes[i].propertyFlags & want) == want)
        {
            type = i;
            break;
        }
    if (type == UINT32_MAX)
    {
        Log::error("VR", "No host visible memory type for the staging buffer.");
        return false;
    }
    VkMemoryAllocateInfo mai = {VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    mai.allocationSize = mr.size;
    mai.memoryTypeIndex = type;
    if (vkAllocateMemory(vk_device, &mai, NULL, &staging_mem) != VK_SUCCESS ||
        vkBindBufferMemory(vk_device, staging, staging_mem, 0) != VK_SUCCESS)
        return false;
    void* ptr = NULL;
    if (vkMapMemory(vk_device, staging_mem, 0, VK_WHOLE_SIZE, 0, &ptr) !=
        VK_SUCCESS)
        return false;
    staging_ptr = (uint8_t*)ptr;
    scratch.resize(max_bytes);
    gui_pixels.assign((size_t)GUI_W * GUI_H * 4, 0);
    gui_draw.assign((size_t)GUI_W * GUI_H * 4, 0);

    Log::info("VR", "Eye buffers %ux%u (STK_VR_SCALE=%.2f), format %d.",
              eyes[0].width, eyes[0].height, scale, (int)format);
    return true;
#endif   // !USE_GLES2
}   // initRender

// ----------------------------------------------------------------------------
/** Copies one eye image (rows bottom to top, as read from GL) into the next
 *  swapchain image of that eye. */
bool VRManager::Impl::uploadEye(int eye, const uint8_t* pixels)
{
    Eye& e = eyes[eye];
    uint32_t index = 0;
    if (!check(xrAcquireSwapchainImage(e.swapchain, NULL, &index),
               "xrAcquireSwapchainImage"))
        return false;
    XrSwapchainImageWaitInfo wi = {XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
    wi.timeout = XR_INFINITE_DURATION;
    if (!check(xrWaitSwapchainImage(e.swapchain, &wi), "xrWaitSwapchainImage"))
        return false;

    const size_t row = (size_t)e.width * 4;
    for (uint32_t y = 0; y < e.height; y++)
        std::memcpy(staging_ptr + y * row, pixels + (e.height - 1 - y) * row,
                    row);

    VkImage image = e.images[index];
    vkResetCommandBuffer(cmd, 0);
    VkCommandBufferBeginInfo bi = {VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(cmd, &bi);

    VkImageMemoryBarrier b = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.srcAccessMask = 0;
    b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, NULL, 0, NULL,
                         1, &b);

    VkBufferImageCopy region = {};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {e.width, e.height, 1};
    vkCmdCopyBufferToImage(cmd, staging, image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);

    b.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    b.newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0,
                         NULL, 0, NULL, 1, &b);
    vkEndCommandBuffer(cmd);

    VkSubmitInfo si = {VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cmd;
    if (vkQueueSubmit(queue, 1, &si, fence) != VK_SUCCESS)
        return false;
    vkWaitForFences(vk_device, 1, &fence, VK_TRUE, UINT64_MAX);
    vkResetFences(vk_device, 1, &fence);

    return check(xrReleaseSwapchainImage(e.swapchain, NULL),
                 "xrReleaseSwapchainImage");
}   // uploadEye

// ----------------------------------------------------------------------------
/** Renders both eyes of the local player's kart through STK's render to
 *  texture path and hands them to the headset. Returns false if nothing
 *  could be rendered (menus, no race running), so the caller submits an
 *  empty frame. */
bool VRManager::Impl::renderEyes(XrTime display_time,
                                 XrCompositionLayerProjectionView out[2])
{
#ifdef USE_GLES2
    return false;
#else
    if (no_render) { last_fail = "STK_VR_NO_RENDER set"; return false; }
    if (!render_ready) { last_fail = "render not ready"; return false; }
    if (!World::getWorld() || !Track::getCurrentTrack() ||
        StateManager::get()->getGameState() != GUIEngine::GAME)
    {
        last_fail = "no race running";
        return false;
    }
    StateManager::ActivePlayer* player = StateManager::get()->getActivePlayer(0);
    AbstractKart* kart = player ? player->getKart() : NULL;
    if (!kart) { last_fail = "no player kart"; return false; }

    XrViewLocateInfo vli = {XR_TYPE_VIEW_LOCATE_INFO};
    vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    vli.displayTime = display_time;
    vli.space = local_space;
    XrViewState vs = {XR_TYPE_VIEW_STATE};
    XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    uint32_t count = 0;
    if (XR_FAILED(xrLocateViews(session, &vli, &vs, 2, &count, views)) ||
        count != 2 ||
        !(vs.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT) ||
        !(vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT))
    {
        last_fail = "head pose not valid";
        return false;
    }

    // The head pose that counts as sitting in the driver's seat.
    if (!have_ref || want_recenter)
    {
        ref_pos[0] = 0.5f * (views[0].pose.position.x + views[1].pose.position.x);
        ref_pos[1] = 0.5f * (views[0].pose.position.y + views[1].pose.position.y);
        ref_pos[2] = 0.5f * (views[0].pose.position.z + views[1].pose.position.z);
        const V3 f = rotateByQuat(views[0].pose.orientation, {0, 0, -1});
        ref_yaw = std::atan2(-f.x, -f.z);
        have_ref = true;
        want_recenter = false;
    }

    // The hands at the same moment, for the wheel overlay.
    bool draw_wheel = wheel_visible;
    V3 hand_pos[2] = {{0, 0, 0}, {0, 0, 0}};
    for (int h = 0; h < 2; h++)
    {
        XrSpaceLocation loc = {XR_TYPE_SPACE_LOCATION};
        if (XR_FAILED(xrLocateSpace(hand_space[h], local_space, display_time,
                                    &loc)) ||
            !(loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT))
            draw_wheel = false;
        hand_pos[h] = {loc.pose.position.x, loc.pose.position.y,
                       loc.pose.position.z};
    }

    const btTransform kart_trans = kart->getSmoothedTrans();
    const float seat_up  = UserConfigParams::m_camera_first_person_height;
    const float seat_fwd = UserConfigParams::m_camera_first_person_forward;

    for (int i = 0; i < 2; i++)
    {
        Eye& e = eyes[i];
        const XrPosef& pose = views[i].pose;

        // Head-relative eye position and orientation, then into kart space.
        const V3 d = {pose.position.x - ref_pos[0],
                      pose.position.y - ref_pos[1],
                      pose.position.z - ref_pos[2]};
        const V3 pos_rel = rotateY(d, -ref_yaw);
        const V3 fwd_rel = rotateY(rotateByQuat(pose.orientation, {0, 0, -1}),
                                   -ref_yaw);
        const V3 up_rel  = rotateY(rotateByQuat(pose.orientation, {0, 1, 0}),
                                   -ref_yaw);

        const Vec3 local = Vec3(0, seat_up, seat_fwd) +
                           toStk(pos_rel) * world_scale;
        const Vec3 eye_w = kart_trans(local);
        const Vec3 fwd_w = kart_trans.getBasis() * toStk(fwd_rel);
        const Vec3 up_w  = kart_trans.getBasis() * toStk(up_rel);

        irr::scene::ICameraSceneNode* cam =
            irr_driver->getSceneManager()->addCameraSceneNode();
        cam->setNearValue(0.1f);
        cam->setFarValue(Track::getCurrentTrack()->getCameraFar());
        cam->setAspectRatio((float)e.width / (float)e.height);
        cam->setFOV(1.5f);
        cam->setPosition(eye_w.toIrrVector());
        cam->setUpVector(up_w.toIrrVector());
        cam->setTarget(Vec3(eye_w + fwd_w).toIrrVector());
        cam->updateAbsolutePosition();

        // Asymmetric frustum from the headset's field of view. Only the
        // x/y terms change, the depth mapping stays what STK expects.
        const XrFovf& fov = views[i].fov;
        const float tl = std::tan(fov.angleLeft),  tr = std::tan(fov.angleRight);
        const float tu = std::tan(fov.angleUp),    td = std::tan(fov.angleDown);
        irr::core::matrix4 proj = cam->getProjectionMatrix();
        proj[0] = 2.0f / (tr - tl);
        proj[5] = 2.0f / (tu - td);
        proj[8] = -(tr + tl) / (tr - tl);
        proj[9] = -(tu + td) / (tu - td);
        cam->setProjectionMatrix(proj);

        e.target->renderToTexture(cam, 0.0f);
        irr_driver->removeCameraSceneNode(cam);

        FrameBuffer* fb = static_cast<GL3RenderTarget*>(e.target.get())
                          ->getFrameBuffer();
        if (!fb || fb->getRTT().empty() || fb->getWidth() != e.width ||
            fb->getHeight() != e.height)
        {
            Log::error("VR", "Unexpected eye framebuffer (%ux%u, wanted %ux%u), "
                       "stopping VR video.", fb ? fb->getWidth() : 0,
                       fb ? fb->getHeight() : 0, e.width, e.height);
            last_fail = "bad eye framebuffer";
            render_ready = false;
            return false;
        }
        GLint old_binding = 0;
        glGetIntegerv(GL_TEXTURE_BINDING_2D, &old_binding);
        glBindTexture(GL_TEXTURE_2D, fb->getRTT()[0]);
        glGetTexImage(GL_TEXTURE_2D, 0, GL_RGBA, GL_UNSIGNED_BYTE,
                      scratch.data());
        glBindTexture(GL_TEXTURE_2D, old_binding);

        if (draw_wheel)
            drawWheelOverlay(scratch.data(), (int)e.width, (int)e.height,
                             pose, views[i].fov, hand_pos[0], hand_pos[1],
                             {std::cos(ref_yaw), 0.0f, -std::sin(ref_yaw)},
                             {-std::sin(ref_yaw), 0.0f, -std::cos(ref_yaw)},
                             wheel_tilt);

        if (!uploadEye(i, scratch.data()))
        {
            last_fail = "upload to headset failed";
            render_ready = false;
            return false;
        }

        out[i] = {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW};
        out[i].pose = pose;
        out[i].fov = fov;
        out[i].subImage.swapchain = e.swapchain;
        out[i].subImage.imageRect = {{0, 0}, {(int32_t)e.width, (int32_t)e.height}};
        out[i].subImage.imageArrayIndex = 0;
    }
    if (!logged_first_frame)
    {
        logged_first_frame = true;
        Log::info("VR", "First VR frame rendered.");
    }
    return true;
#endif   // !USE_GLES2
}   // renderEyes

// ----------------------------------------------------------------------------
bool VRManager::Impl::inMenu() const
{
    return StateManager::get()->getGameState() != GUIEngine::GAME ||
           GUIEngine::ModalDialog::isADialogActive() ||
           GUIEngine::ScreenKeyboard::isActive();
}   // inMenu

// ----------------------------------------------------------------------------
/** Head position (middle between the eyes) and yaw in the local space. */
bool VRManager::Impl::locateHead(XrTime t, float pos[3], float& yaw)
{
    XrViewLocateInfo vli = {XR_TYPE_VIEW_LOCATE_INFO};
    vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
    vli.displayTime = t;
    vli.space = local_space;
    XrViewState vs = {XR_TYPE_VIEW_STATE};
    XrView views[2] = {{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
    uint32_t count = 0;
    if (XR_FAILED(xrLocateViews(session, &vli, &vs, 2, &count, views)) ||
        count != 2 ||
        !(vs.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT) ||
        !(vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT))
        return false;
    pos[0] = 0.5f * (views[0].pose.position.x + views[1].pose.position.x);
    pos[1] = 0.5f * (views[0].pose.position.y + views[1].pose.position.y);
    pos[2] = 0.5f * (views[0].pose.position.z + views[1].pose.position.z);
    const V3 f = rotateByQuat(views[0].pose.orientation, {0, 0, -1});
    yaw = std::atan2(-f.x, -f.z);
    return true;
}   // locateHead

// ----------------------------------------------------------------------------
/** Uploads the captured GUI picture and fills in the quad layer that shows
 *  it: big and fixed in the room for menus, smaller and kart-fixed (the
 *  seat is the origin) for the race HUD. Also finds where the right
 *  controller points at the menu. */
bool VRManager::Impl::prepareGui(XrTime t, const XrPosef hand_pose[2],
                                 const bool hand_ok[2],
                                 XrCompositionLayerQuad& layer)
{
    if (!gui_valid || !eyes[2].swapchain)
    {
        ptr_valid = false;
        gui_gate = !eyes[2].swapchain ? "no gui swapchain" :
                   gui_gl_failed ? "capture buffers failed" : "no capture yet";
        return false;
    }
    const bool menu = inMenu();
    float pos[3];
    float yaw;
    float width, dist, y_off = 0.0f;
    if (menu)
    {
        if (!menu_placed || !was_menu || menu_relocate)
        {
            if (locateHead(t, menu_pos, menu_yaw))
            {
                menu_placed = true;
                menu_relocate = false;
            }
        }
        if (!menu_placed)
        {
            gui_gate = "no head pose";
            return false;
        }
        for (int i = 0; i < 3; i++) pos[i] = menu_pos[i];
        yaw = menu_yaw;
        width = 2.2f;
        dist = 1.6f;
        if (const char* e = std::getenv("STK_VR_MENU_SIZE"))
            width = std::max(0.5f, std::min(6.0f, (float)std::atof(e)));
    }
    else
    {
        if (!have_ref)
        {
            ptr_valid = false;
            was_menu = false;
            gui_gate = "hud waits for seat pose";
            return false;
        }
        for (int i = 0; i < 3; i++) pos[i] = ref_pos[i];
        yaw = ref_yaw;
        width = 1.0f;
        dist = 1.3f;
        y_off = -0.05f;
        if (const char* e = std::getenv("STK_VR_HUD_SIZE"))
            width = std::max(0.3f, std::min(4.0f, (float)std::atof(e)));
        if (const char* e = std::getenv("STK_VR_HUD_DIST"))
            dist = std::max(0.5f, std::min(5.0f, (float)std::atof(e)));
    }
    was_menu = menu;
    // Keep the window's real aspect ratio: the picture is stretched to
    // GUI_W x GUI_H, the panel undoes that. The height stays what a 16:9
    // panel of this width would have.
    const float height = width * 9.0f / 16.0f;
    if (gui_src_w > 0 && gui_src_h > 0)
        width = height * (float)gui_src_w / (float)gui_src_h;

    // Forward, right and normal (towards the viewer) of the panel.
    const V3 fwd = {-std::sin(yaw), 0.0f, -std::cos(yaw)};
    const V3 right = {std::cos(yaw), 0.0f, -std::sin(yaw)};
    const V3 centre = {pos[0] + fwd.x * dist, pos[1] + y_off,
                       pos[2] + fwd.z * dist};

    // Where the right controller points at the panel.
    ptr_valid = false;
    if (menu && hand_ok[1])
    {
        float pitch_deg = 0.0f;
        if (const char* e = std::getenv("STK_VR_POINTER_PITCH"))
            pitch_deg = (float)std::atof(e);
        const float th = pitch_deg * 3.14159265f / 180.0f;
        const V3 d = rotateByQuat(hand_pose[1].orientation,
                                  {0.0f, std::sin(th), -std::cos(th)});
        const V3 o = {hand_pose[1].position.x, hand_pose[1].position.y,
                      hand_pose[1].position.z};
        const V3 n = {-fwd.x, 0.0f, -fwd.z};
        const float den = d.x * n.x + d.y * n.y + d.z * n.z;
        const float num = (centre.x - o.x) * n.x + (centre.y - o.y) * n.y +
                          (centre.z - o.z) * n.z;
        if (den < -1e-4f && num < 0.0f)
        {
            const float tt = num / den;
            const V3 hit = {o.x + d.x * tt - centre.x, o.y + d.y * tt - centre.y,
                            o.z + d.z * tt - centre.z};
            const float u = (hit.x * right.x + hit.z * right.z) / width + 0.5f;
            const float v = hit.y / height + 0.5f;
            if (u >= 0.0f && u < 1.0f && v >= 0.0f && v < 1.0f)
            {
                ptr_valid = true;
                ptr_u = u;
                ptr_v = v;
            }
        }
    }

    // The picture, with a pointer dot in menus.
    const uint8_t* src = gui_pixels.data();
    if (menu && ptr_valid)
    {
        gui_draw = gui_pixels;
        const float cx = ptr_u * GUI_W, cy = ptr_v * GUI_H;
        static const uint8_t white[3] = {255, 255, 255};
        static const uint8_t dark[3] = {20, 20, 20};
        stampDisc(gui_draw.data(), GUI_W, GUI_H, cx, cy, 11.0f, white);
        stampDisc(gui_draw.data(), GUI_W, GUI_H, cx, cy, 8.0f, dark);
        stampDisc(gui_draw.data(), GUI_W, GUI_H, cx, cy, 4.0f, white);
        src = gui_draw.data();
    }
    if (!uploadEye(2, src))
    {
        gui_gate = "upload failed";
        return false;
    }
    gui_gate = menu ? (ptr_valid ? "menu, pointing" : "menu") : "hud";

    layer = {XR_TYPE_COMPOSITION_LAYER_QUAD};
    layer.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
    layer.space = local_space;
    layer.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
    layer.subImage.swapchain = eyes[2].swapchain;
    layer.subImage.imageRect = {{0, 0}, {GUI_W, GUI_H}};
    layer.subImage.imageArrayIndex = 0;
    layer.pose.orientation = {0.0f, std::sin(yaw * 0.5f), 0.0f,
                              std::cos(yaw * 0.5f)};
    layer.pose.position = {centre.x, centre.y, centre.z};
    layer.size = {width, height};
    return true;
}   // prepareGui

// ----------------------------------------------------------------------------
/** Turns the pointer into mouse events for STK's menus: the right trigger
 *  clicks, B goes back. */
void VRManager::Impl::pointerEvents(const VRHandState& right, bool menu)
{
    auto post = [&](irr::EMOUSE_INPUT_EVENT type, int x, int y, bool down) {
        irr::SEvent ev;
        std::memset(&ev, 0, sizeof(ev));
        ev.EventType = irr::EET_MOUSE_INPUT_EVENT;
        ev.MouseInput.X = x;
        ev.MouseInput.Y = y;
        ev.MouseInput.Wheel = 0.0f;
        ev.MouseInput.Event = type;
        ev.MouseInput.ButtonStates = down ? irr::EMBSM_LEFT : 0;
        irr_driver->getDevice()->postEventFromUser(ev);
    };

    if (!menu)
    {
        if (ptr_down && ptr_x >= 0)
            post(irr::EMIE_LMOUSE_LEFT_UP, ptr_x, ptr_y, false);
        ptr_down = false;
        prev_back = false;
        return;
    }

    if (ptr_valid)
    {
        const irr::core::dimension2du sz = irr_driver->getActualScreenSize();
        const int x = std::max(0, std::min((int)sz.Width - 1,
                                           (int)(ptr_u * sz.Width)));
        const int y = std::max(0, std::min((int)sz.Height - 1,
                                           (int)((1.0f - ptr_v) * sz.Height)));
        if (x != ptr_x || y != ptr_y)
        {
            ptr_x = x;
            ptr_y = y;
            post(irr::EMIE_MOUSE_MOVED, x, y, ptr_down);
        }
        const bool click = right.trigger > 0.6f;
        if (click && !ptr_down)
        {
            ptr_down = true;
            post(irr::EMIE_LMOUSE_PRESSED_DOWN, x, y, true);
        }
    }
    if (ptr_down && right.trigger < 0.4f)
    {
        ptr_down = false;
        if (ptr_x >= 0)
            post(irr::EMIE_LMOUSE_LEFT_UP, ptr_x, ptr_y, false);
    }

    if (right.secondary && !prev_back)
        StateManager::get()->escapePressed();
    prev_back = right.secondary;
}   // pointerEvents

// ----------------------------------------------------------------------------
/** Called by the renderer right before it draws STK's 2D GUI (HUD, menus,
 *  dialogs): everything goes into a transparent texture instead of the
 *  window, so it can be shown in the headset. */
void VRManager::beginGuiCapture()
{
#ifndef USE_GLES2
    Impl& s = *m_impl;
    if (!s.render_ready || s.gui_gl_failed || s.gui_capturing)
        return;
    const irr::core::dimension2du sz = irr_driver->getActualScreenSize();
    if (sz.Width == 0 || sz.Height == 0)
        return;
    auto makeTarget = [](unsigned& fbo, unsigned& tex, int w, int h) {
        if (fbo) glDeleteFramebuffers(1, &fbo);
        if (tex) glDeleteTextures(1, &tex);
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA,
                     GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glGenFramebuffers(1, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                               GL_TEXTURE_2D, tex, 0);
        return glCheckFramebufferStatus(GL_FRAMEBUFFER) ==
               GL_FRAMEBUFFER_COMPLETE;
    };
    GLint old_fb = 0, old_tex = 0;
    glGetIntegerv(GL_FRAMEBUFFER_BINDING, &old_fb);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &old_tex);
    if (!s.gui_fbo || s.gui_src_w != (int)sz.Width ||
        s.gui_src_h != (int)sz.Height)
    {
        s.gui_src_w = sz.Width;
        s.gui_src_h = sz.Height;
        const bool ok = makeTarget(s.gui_fbo, s.gui_tex, s.gui_src_w,
                                   s.gui_src_h) &&
                        makeTarget(s.gui_small_fbo, s.gui_small_tex,
                                   Impl::GUI_W, Impl::GUI_H);
        glBindTexture(GL_TEXTURE_2D, old_tex);
        if (!ok)
        {
            Log::error("VR", "Could not create the GUI capture buffers, "
                       "HUD and menus will not show in the headset.");
            s.gui_gl_failed = true;
            glBindFramebuffer(GL_FRAMEBUFFER, old_fb);
            return;
        }
    }
    glBindTexture(GL_TEXTURE_2D, old_tex);
    s.gui_prev_fb = old_fb;
    // The race HUD is drawn into a transparent texture of its own. Menus
    // are opaque, so they are simply read back from the finished window.
    s.gui_redirected = World::getWorld() != NULL;
    if (s.gui_redirected)
    {
        glBindFramebuffer(GL_FRAMEBUFFER, s.gui_fbo);
        glDisable(GL_SCISSOR_TEST);
        glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
        glClear(GL_COLOR_BUFFER_BIT);
    }
    s.gui_capturing = true;
    static bool logged_sizes = false;
    if (!logged_sizes)
    {
        logged_sizes = true;
        int ww = 0, wh = 0, dw = 0, dh = 0;
        GLint vp[4] = {0, 0, 0, 0};
        glGetIntegerv(GL_VIEWPORT, vp);
        if (SDL_Window* win = SDL_GL_GetCurrentWindow())
        {
            SDL_GetWindowSize(win, &ww, &wh);
            SDL_GL_GetDrawableSize(win, &dw, &dh);
        }
        const irr::core::dimension2du fs = irr_driver->getFrameSize();
        Log::info("VR", "GUI sizes: actual %ux%u, frame %ux%u, SDL window "
                  "%dx%d, SDL drawable %dx%d, GL viewport %d,%d %dx%d",
                  sz.Width, sz.Height, fs.Width, fs.Height, ww, wh, dw, dh,
                  vp[0], vp[1], vp[2], vp[3]);
    }
#endif
}   // beginGuiCapture

// ----------------------------------------------------------------------------
/** Ends the capture. With copy_to_screen the picture is also copied to the
 *  window (menus), otherwise the window only shows the 3D scene. */
void VRManager::endGuiCapture(bool copy_to_screen)
{
#ifndef USE_GLES2
    Impl& s = *m_impl;
    if (!s.gui_capturing)
        return;
    s.gui_capturing = false;

    // Down to the size shown in the headset, then to the CPU.
    GLint old_read_buffer = GL_BACK;
    glBindFramebuffer(GL_READ_FRAMEBUFFER,
                      s.gui_redirected ? s.gui_fbo : 0);
    if (!s.gui_redirected)
    {
        glGetIntegerv(GL_READ_BUFFER, &old_read_buffer);
        glReadBuffer(GL_BACK);
    }
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s.gui_small_fbo);
    glBlitFramebuffer(0, 0, s.gui_src_w, s.gui_src_h, 0, 0, Impl::GUI_W,
                      Impl::GUI_H, GL_COLOR_BUFFER_BIT, GL_LINEAR);
    if (!s.gui_redirected)
        glReadBuffer((GLenum)old_read_buffer);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, s.gui_small_fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, Impl::GUI_W, Impl::GUI_H, GL_RGBA, GL_UNSIGNED_BYTE,
                 s.gui_pixels.data());

    // STK blends the GUI onto a transparent picture, so the colours come out
    // multiplied by alpha and alpha itself comes out squared. Undo the
    // squaring so the headset can blend it properly.
    static uint8_t root[256];
    static bool root_ready = false;
    if (!root_ready)
    {
        for (int i = 0; i < 256; i++)
            root[i] = (uint8_t)std::lround(std::sqrt(i / 255.0f) * 255.0f);
        root_ready = true;
    }
    // Menus are fully opaque, STK does not write a usable alpha there. In
    // the race, pixels that got colour but no alpha count as solid.
    uint8_t* p = s.gui_pixels.data();
    for (size_t i = 0, n = (size_t)Impl::GUI_W * Impl::GUI_H; i < n; i++)
    {
        uint8_t* q = p + i * 4;
        if (copy_to_screen)
            q[3] = 255;
        else if (q[3] == 0)
            q[3] = std::max(q[0], std::max(q[1], q[2]));
        else
            q[3] = root[q[3]];
    }
    s.gui_valid = true;

    // How much of the picture is not black, and an optional dump to a file.
    {
        int lit = 0, total = 0;
        for (size_t i = 0, n = (size_t)Impl::GUI_W * Impl::GUI_H; i < n; i += 16)
        {
            total++;
            if (p[i * 4] > 8 || p[i * 4 + 1] > 8 || p[i * 4 + 2] > 8)
                lit++;
        }
        s.gui_lit = total ? lit * 100 / total : 0;
        if (std::getenv("STK_VR_DUMP_GUI") && (s.gui_dump_counter++ % 180) == 0)
        {
            if (FILE* f = std::fopen("/tmp/stk_vr_gui.ppm", "wb"))
            {
                std::fprintf(f, "P6\n%d %d\n255\n", Impl::GUI_W, Impl::GUI_H);
                for (int y = Impl::GUI_H - 1; y >= 0; y--)
                    for (int x = 0; x < Impl::GUI_W; x++)
                        std::fwrite(p + ((size_t)y * Impl::GUI_W + x) * 4, 1, 3, f);
                std::fclose(f);
            }
        }
    }

    if (copy_to_screen && s.gui_redirected)
    {
        glBindFramebuffer(GL_READ_FRAMEBUFFER, s.gui_fbo);
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, s.gui_prev_fb);
        glBlitFramebuffer(0, 0, s.gui_src_w, s.gui_src_h, 0, 0, s.gui_src_w,
                          s.gui_src_h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, s.gui_prev_fb);
#endif
}   // endGuiCapture

// ----------------------------------------------------------------------------
void VRManager::update(float dt)
{
    Impl& s = *m_impl;
    if (s.dead)
        return;
    const auto frame_start = std::chrono::steady_clock::now();

    XrEventDataBuffer ev = {XR_TYPE_EVENT_DATA_BUFFER};
    while (xrPollEvent(s.instance, &ev) == XR_SUCCESS)
    {
        if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED)
        {
            s.state = ((const XrEventDataSessionStateChanged*)&ev)->state;
            Log::info("VR", "Session state %d", (int)s.state);
            if (s.state == XR_SESSION_STATE_READY)
            {
                XrSessionBeginInfo sbi = {XR_TYPE_SESSION_BEGIN_INFO};
                sbi.primaryViewConfigurationType =
                    XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                if (!s.check(xrBeginSession(s.session, &sbi), "xrBeginSession"))
                {
                    s.dead = true;
                    return;
                }
                s.running = true;
                if (!s.render_tried)
                {
                    s.no_render = std::getenv("STK_VR_NO_RENDER") != NULL;
                    s.render_ready = !s.no_render && s.initRender();
                }
            }
            else if (s.state == XR_SESSION_STATE_STOPPING)
            {
                xrEndSession(s.session);
                s.running = false;
            }
            else if (s.state == XR_SESSION_STATE_EXITING ||
                     s.state == XR_SESSION_STATE_LOSS_PENDING)
            {
                Log::info("VR", "The VR session ended, VR input is off.");
                s.running = false;
                s.dead = true;
                return;
            }
        }
        else if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING)
        {
            s.dead = true;
            return;
        }
        ev = {XR_TYPE_EVENT_DATA_BUFFER};
    }
    if (!s.running)
        return;

    // One empty frame per main loop iteration. This blocks until the
    // headset wants the next frame.
    XrFrameState fs = {XR_TYPE_FRAME_STATE};
    if (!s.check(xrWaitFrame(s.session, NULL, &fs), "xrWaitFrame") ||
        !s.check(xrBeginFrame(s.session, NULL), "xrBeginFrame"))
    {
        s.dead = true;
        return;
    }

    VRHandState hand[2] = {};
    XrPosef hand_pose[2] = {};
    bool hand_ok[2] = {false, false};
    if (s.state == XR_SESSION_STATE_FOCUSED)
    {
        XrActiveActionSet active = {s.action_set, XR_NULL_PATH};
        XrActionsSyncInfo si = {XR_TYPE_ACTIONS_SYNC_INFO};
        si.countActiveActionSets = 1;
        si.activeActionSets = &active;
        xrSyncActions(s.session, &si);

        for (int i = 0; i < 2; i++)
        {
            auto getFloat = [&](XrAction a) {
                XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO};
                gi.action = a;
                gi.subactionPath = s.hand_path[i];
                XrActionStateFloat st = {XR_TYPE_ACTION_STATE_FLOAT};
                if (XR_FAILED(xrGetActionStateFloat(s.session, &gi, &st)))
                    return 0.0f;
                return st.isActive ? st.currentState : 0.0f;
            };
            auto getBool = [&](XrAction a) {
                XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO};
                gi.action = a;
                gi.subactionPath = s.hand_path[i];
                XrActionStateBoolean st = {XR_TYPE_ACTION_STATE_BOOLEAN};
                if (XR_FAILED(xrGetActionStateBoolean(s.session, &gi, &st)))
                    return false;
                return st.isActive && st.currentState == XR_TRUE;
            };
            XrSpaceLocation loc = {XR_TYPE_SPACE_LOCATION};
            if (XR_SUCCEEDED(xrLocateSpace(s.hand_space[i], s.local_space,
                                           fs.predictedDisplayTime, &loc)))
            {
                hand[i].tracked = (loc.locationFlags &
                    XR_SPACE_LOCATION_POSITION_VALID_BIT) != 0;
                hand[i].position = {loc.pose.position.x, loc.pose.position.y,
                                    loc.pose.position.z};
            }
            // The aim pose is what the controller points at (menus).
            XrSpaceLocation aloc = {XR_TYPE_SPACE_LOCATION};
            if (XR_SUCCEEDED(xrLocateSpace(s.aim_space[i], s.local_space,
                                           fs.predictedDisplayTime, &aloc)) &&
                (aloc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT) &&
                (aloc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT))
            {
                hand_pose[i] = aloc.pose;
                hand_ok[i] = true;
            }
            hand[i].trigger = getFloat(s.act_trigger);
            hand[i].grip = getFloat(s.act_squeeze);
            hand[i].primary = getBool(s.act_primary);
            hand[i].secondary = getBool(s.act_second);
            hand[i].thumbstick_click = getBool(s.act_stick);
            hand[i].menu = getBool(s.act_menu);
        }
    }

    const VRDriveOutput out = s.steering.update(dt, hand[0], hand[1]);
    if (out.recenter && !s.prev_recenter)
        s.want_recenter = true;
    s.prev_recenter = out.recenter;
    s.wheel_visible = out.wheel_grabbed;
    if (out.recenter && !s.prev_menu_recenter)
        s.menu_relocate = true;
    s.prev_menu_recenter = out.recenter;

    XrCompositionLayerProjectionView layer_views[2];
    XrCompositionLayerProjection layer = {XR_TYPE_COMPOSITION_LAYER_PROJECTION};
    XrCompositionLayerQuad gui_layer = {XR_TYPE_COMPOSITION_LAYER_QUAD};
    const XrCompositionLayerBaseHeader* layers[2];
    int layer_count = 0;
    bool have_layer = false;
    if (!fs.shouldRender)
        s.last_fail = "runtime says do not render";
    if (fs.shouldRender)
    {
        const auto r0 = std::chrono::steady_clock::now();
        have_layer = s.renderEyes(fs.predictedDisplayTime, layer_views);
        if (have_layer)
        {
            s.stat_rendered++;
            s.stat_render_ms += std::chrono::duration<double, std::milli>(
                std::chrono::steady_clock::now() - r0).count();
        }
        if (have_layer)
        {
            layer.space = s.local_space;
            layer.viewCount = 2;
            layer.views = layer_views;
        }
    }

    if (have_layer)
        layers[layer_count++] = (const XrCompositionLayerBaseHeader*)&layer;
    if (fs.shouldRender && s.render_ready &&
        s.prepareGui(fs.predictedDisplayTime, hand_pose, hand_ok, gui_layer))
        layers[layer_count++] = (const XrCompositionLayerBaseHeader*)&gui_layer;

    XrFrameEndInfo fei = {XR_TYPE_FRAME_END_INFO};
    fei.displayTime = fs.predictedDisplayTime;
    fei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
    fei.layerCount = layer_count;
    fei.layers = layer_count ? layers : NULL;
    if (!s.check(xrEndFrame(s.session, &fei), "xrEndFrame"))
    {
        s.dead = true;
        return;
    }

    driveKart(out);
    s.pointerEvents(hand[1], s.inMenu());

    // Status line every two seconds, to see what is going on.
    const auto now = std::chrono::steady_clock::now();
    s.stat_frames++;
    s.stat_frame_ms += std::chrono::duration<double, std::milli>(
        now - frame_start).count();
    const double secs = std::chrono::duration<double>(now - s.stat_time).count();
    if (secs >= 2.0)
    {
        Log::info("VR", "%.0f loops/s, rendered %d, eyes %.1f ms, loop work "
                  "%.1f ms | video: %s | input: %s | L%c R%c steer %+.2f "
                  "accel %.2f%s | kart: speed %.1f accel %.2f brake %d "
                  "look %d phase %d cam %d anim %d ground %d vel %.1f pos %.0f,%.0f | gui: %s (%d%% lit)",
                  s.stat_frames / secs, s.stat_rendered,
                  s.stat_rendered ? s.stat_render_ms / s.stat_rendered : 0.0,
                  s.stat_frames ? s.stat_frame_ms / s.stat_frames : 0.0,
                  s.stat_rendered ? "ok" : s.last_fail, s.gate,
                  hand[0].tracked ? '#' : '.', hand[1].tracked ? '#' : '.',
                  out.steer, out.accel, out.brake ? " BRAKE" : "",
                  s.kart_speed, s.kart_accel, (int)s.kart_brake,
                  (int)s.kart_look_back, s.world_phase, s.cam_mode,
                  s.kart_anim, s.kart_ground, s.kart_vz, s.kart_x, s.kart_z,
                  s.gui_gate, s.gui_lit);
        s.stat_frames = s.stat_rendered = 0;
        s.stat_render_ms = s.stat_frame_ms = 0;
        s.stat_time = now;
    }
}   // update

// ----------------------------------------------------------------------------
/** Sends the controller state to the first local player's kart, the same way
 *  InputManager::dispatchInput does for a keyboard or gamepad. */
void VRManager::driveKart(const VRDriveOutput& out)
{
    Impl& s = *m_impl;

    // Pause on the rising edge of the menu button, only while racing.
    if (out.pause && !s.last_pause &&
        StateManager::get()->getGameState() == GUIEngine::GAME)
        StateManager::get()->escapePressed();
    s.last_pause = out.pause;

    if (StateManager::get()->getGameState() != GUIEngine::GAME ||
        GUIEngine::ModalDialog::isADialogActive() ||
        GUIEngine::ScreenKeyboard::isActive() ||
        !RaceManager::get() || RaceManager::get()->isWatchingReplay())
    {
        s.gate = StateManager::get()->getGameState() != GUIEngine::GAME ?
                 "waiting (not in a race)" : "blocked (dialog or replay)";
        s.sent_controller = NULL;
        return;
    }
    StateManager::ActivePlayer* player = StateManager::get()->getActivePlayer(0);
    AbstractKart* kart = player ? player->getKart() : NULL;
    Controller* controller = kart ? kart->getController() : NULL;
    if (!controller)
    {
        s.gate = "no kart controller";
        s.sent_controller = NULL;
        return;
    }
    s.gate = "driving";
    if (controller != s.sent_controller)
    {
        // New race or new kart: forget what was sent before.
        for (int i = 0; i < PA_COUNT; i++)
            s.sent[i] = -1;
        s.sent_controller = controller;
    }

    // Steering, pedals, nitro and drift are sent every frame: the game
    // itself resets them at times (start penalty, rescue, crashes), and a
    // value that was only sent when it changed would then stay lost until
    // the trigger is released and pressed again. Fire, rescue and look back
    // are only sent on changes, so holding them does not repeat the action.
    auto send = [&](PlayerAction a, int value, bool always) {
        if (!always && s.sent[a] == value)
            return;
        s.sent[a] = value;
        controller->action(a, value);
    };
    const float steer = std::max(-1.0f, std::min(1.0f, out.steer));
    const int sv = (int)std::lround(std::fabs(steer) * 32767.0f);
    send(PA_STEER_LEFT,  steer > 0 ? sv : 0, true);
    send(PA_STEER_RIGHT, steer < 0 ? sv : 0, true);
    send(PA_ACCEL, (int)std::lround(std::max(0.0f, std::min(1.0f, out.accel))
                                    * 32768.0f), true);
    send(PA_BRAKE, out.brake ? 32768 : 0, true);
    send(PA_NITRO, out.nitro ? 32768 : 0, true);
    send(PA_DRIFT, out.drift ? 32768 : 0, true);
    // The kart only drives while STK's "look back" state is on (found by
    // testing, the exact reason is still unknown). The headset view does not
    // depend on it, so it is held on, except while the fire button is held:
    // STK throws weapons backwards when "look back" is on. B still looks
    // back like normal. STK_VR_FREE_LOOK_BACK=1 turns the holding off.
    // Off by default now (kart body visible fixed driving). STK_VR_HOLD_LOOK_BACK=1
    // turns the old workaround back on.
    static const bool hold_look_back =
        std::getenv("STK_VR_HOLD_LOOK_BACK") != NULL;
    const bool look_back = out.look_back || (hold_look_back && !out.fire);
    send(PA_LOOK_BACK, look_back ? 32768 : 0, false);
    send(PA_FIRE, out.fire ? 32768 : 0, false);
    send(PA_RESCUE, out.rescue ? 32768 : 0, false);

    // For the status line.
    s.kart_speed = kart->getSpeed();
    s.kart_accel = kart->getControls().getAccel();
    s.kart_brake = kart->getControls().getBrake();
    s.kart_look_back = kart->getControls().getLookBack();
    s.world_phase = (int)World::getWorld()->getPhase();
    Camera* cam0 = Camera::getNumCameras() ? Camera::getCamera(0) : NULL;
    s.cam_mode = cam0 ? (int)cam0->getMode() : -1;
    s.kart_anim = kart->getKartAnimation() ? 1 : 0;
    s.kart_ground = kart->isOnGround() ? 1 : 0;
    s.kart_vz = kart->getVelocity().length();
    s.kart_x = kart->getXYZ().getX();
    s.kart_z = kart->getXYZ().getZ();
}   // driveKart

#endif   // ENABLE_VR
