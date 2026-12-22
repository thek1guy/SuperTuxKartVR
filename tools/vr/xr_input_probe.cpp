// Standalone OpenXR controller probe for the STK VR project. Not part of the
// game build.
//
// Connects to the active OpenXR runtime (WiVRn), opens a session without
// rendering anything, reads both Touch controllers and runs the readings
// through VRSteering (src/vr/vr_steering.*), printing what the kart would do.
//
// Build and run from the repository root (Arch: sudo pacman -S openxr):
//
//   g++ -std=c++17 -Wall -Wextra -I src tools/vr/xr_input_probe.cpp src/vr/vr_steering.cpp -lopenxr_loader -lvulkan -o xr_input_probe
//   ./xr_input_probe
//
// Put the headset on with the WiVRn app connected. Controller values only
// appear once the session state shows FOCUSED. The wheel is live whenever
// both hands are tracked, 8..80 cm apart; turning your hands like a wheel
// changes "steer". Mapping:
//   right trigger = gas        left trigger = brake / reverse
//   right grip    = fire       left grip    = nitro
//   A = drift   B = look back  Y = rescue   thumbstick click = re-zero wheel
//   left menu button (the three lines) = pause
// Ctrl+C quits.

#include "vr/vr_steering.hpp"

#define XR_USE_GRAPHICS_API_VULKAN
#include <vulkan/vulkan.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <time.h>
#include <vector>

// ----------------------------------------------------------------------------
static volatile std::sig_atomic_t g_quit = 0;
static void onSignal(int) { g_quit = 1; }

static XrInstance g_instance = XR_NULL_HANDLE;

static const char* resultName(XrResult r)
{
    static char buf[XR_MAX_RESULT_STRING_SIZE];
    if (g_instance != XR_NULL_HANDLE &&
        XR_SUCCEEDED(xrResultToString(g_instance, r, buf)))
        return buf;
    std::snprintf(buf, sizeof(buf), "XrResult(%d)", (int)r);
    return buf;
}

#define XR_CHECK(call)                                                      \
    do {                                                                    \
        XrResult r_ = (call);                                               \
        if (XR_FAILED(r_)) {                                                \
            std::fprintf(stderr, "\n%s:%d: %s failed: %s\n", __FILE__,      \
                         __LINE__, #call, resultName(r_));                  \
            std::exit(1);                                                   \
        }                                                                   \
    } while (0)

#define VK_CHECK(call)                                                      \
    do {                                                                    \
        VkResult r_ = (call);                                               \
        if (r_ != VK_SUCCESS) {                                             \
            std::fprintf(stderr, "\n%s:%d: %s failed: VkResult %d\n",       \
                         __FILE__, __LINE__, #call, (int)r_);               \
            std::exit(1);                                                   \
        }                                                                   \
    } while (0)

static XrPath path(const char* s)
{
    XrPath p = XR_NULL_PATH;
    XR_CHECK(xrStringToPath(g_instance, s, &p));
    return p;
}

static const char* stateName(XrSessionState s)
{
    switch (s)
    {
    case XR_SESSION_STATE_IDLE:         return "IDLE";
    case XR_SESSION_STATE_READY:        return "READY";
    case XR_SESSION_STATE_SYNCHRONIZED: return "SYNCHRONIZED";
    case XR_SESSION_STATE_VISIBLE:      return "VISIBLE";
    case XR_SESSION_STATE_FOCUSED:      return "FOCUSED";
    case XR_SESSION_STATE_STOPPING:     return "STOPPING";
    case XR_SESSION_STATE_LOSS_PENDING: return "LOSS_PENDING";
    case XR_SESSION_STATE_EXITING:      return "EXITING";
    default:                            return "UNKNOWN";
    }
}

static bool hasExtension(const std::vector<XrExtensionProperties>& list,
                         const char* name)
{
    for (const auto& e : list)
        if (std::strcmp(e.extensionName, name) == 0)
            return true;
    return false;
}

// ----------------------------------------------------------------------------
int main()
{
    std::signal(SIGINT, onSignal);
    std::signal(SIGTERM, onSignal);

    // ---- Instance ---------------------------------------------------------
    uint32_t ext_count = 0;
    XR_CHECK(xrEnumerateInstanceExtensionProperties(nullptr, 0, &ext_count,
                                                    nullptr));
    std::vector<XrExtensionProperties> exts(ext_count,
                                    {XR_TYPE_EXTENSION_PROPERTIES});
    XR_CHECK(xrEnumerateInstanceExtensionProperties(nullptr, ext_count,
                                                    &ext_count, exts.data()));

    if (!hasExtension(exts, XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME))
    {
        std::fprintf(stderr, "The runtime has no %s. Extensions it offers:\n",
                     XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME);
        for (const auto& e : exts)
            std::fprintf(stderr, "  %s\n", e.extensionName);
        return 1;
    }
    std::vector<const char*> enabled = {XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME};
    const bool have_touch_plus =
        hasExtension(exts, XR_META_TOUCH_CONTROLLER_PLUS_EXTENSION_NAME);
    if (have_touch_plus)
        enabled.push_back(XR_META_TOUCH_CONTROLLER_PLUS_EXTENSION_NAME);

    XrInstanceCreateInfo ici = {XR_TYPE_INSTANCE_CREATE_INFO};
    std::strncpy(ici.applicationInfo.applicationName, "STK VR input probe",
                 XR_MAX_APPLICATION_NAME_SIZE - 1);
    ici.applicationInfo.applicationVersion = 1;
    std::strncpy(ici.applicationInfo.engineName, "none",
                 XR_MAX_ENGINE_NAME_SIZE - 1);
    ici.applicationInfo.apiVersion = XR_CURRENT_API_VERSION;
    ici.enabledExtensionCount = (uint32_t)enabled.size();
    ici.enabledExtensionNames = enabled.data();
    {
        XrResult r = xrCreateInstance(&ici, &g_instance);
        if (XR_FAILED(r))
        {
            std::fprintf(stderr,
                "xrCreateInstance failed (%d). Is WiVRn the active OpenXR "
                "runtime and is its server running?\n", (int)r);
            return 1;
        }
    }

    XrInstanceProperties ip = {XR_TYPE_INSTANCE_PROPERTIES};
    XR_CHECK(xrGetInstanceProperties(g_instance, &ip));
    std::printf("Runtime: %s %u.%u.%u\n", ip.runtimeName,
                XR_VERSION_MAJOR(ip.runtimeVersion),
                XR_VERSION_MINOR(ip.runtimeVersion),
                XR_VERSION_PATCH(ip.runtimeVersion));

    XrSystemGetInfo sgi = {XR_TYPE_SYSTEM_GET_INFO};
    sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId system_id = XR_NULL_SYSTEM_ID;
    {
        XrResult r = xrGetSystem(g_instance, &sgi, &system_id);
        if (XR_FAILED(r))
        {
            std::fprintf(stderr,
                "No headset found (%s). Connect the WiVRn app on the Quest "
                "first.\n", resultName(r));
            return 1;
        }
    }
    XrSystemProperties sp = {XR_TYPE_SYSTEM_PROPERTIES};
    XR_CHECK(xrGetSystemProperties(g_instance, system_id, &sp));
    std::printf("System:  %s\n", sp.systemName);

    // ---- Vulkan, created through the runtime ------------------------------
    PFN_xrGetVulkanGraphicsRequirements2KHR getReqs = nullptr;
    PFN_xrCreateVulkanInstanceKHR createVkInstance = nullptr;
    PFN_xrGetVulkanGraphicsDevice2KHR getVkDevice = nullptr;
    PFN_xrCreateVulkanDeviceKHR createVkDevice = nullptr;
    XR_CHECK(xrGetInstanceProcAddr(g_instance,
        "xrGetVulkanGraphicsRequirements2KHR", (PFN_xrVoidFunction*)&getReqs));
    XR_CHECK(xrGetInstanceProcAddr(g_instance, "xrCreateVulkanInstanceKHR",
        (PFN_xrVoidFunction*)&createVkInstance));
    XR_CHECK(xrGetInstanceProcAddr(g_instance, "xrGetVulkanGraphicsDevice2KHR",
        (PFN_xrVoidFunction*)&getVkDevice));
    XR_CHECK(xrGetInstanceProcAddr(g_instance, "xrCreateVulkanDeviceKHR",
        (PFN_xrVoidFunction*)&createVkDevice));

    XrGraphicsRequirementsVulkan2KHR reqs =
        {XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN2_KHR};
    XR_CHECK(getReqs(g_instance, system_id, &reqs));

    VkApplicationInfo app = {VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "STK VR input probe";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo vici = {VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    vici.pApplicationInfo = &app;

    XrVulkanInstanceCreateInfoKHR xvici =
        {XR_TYPE_VULKAN_INSTANCE_CREATE_INFO_KHR};
    xvici.systemId = system_id;
    xvici.pfnGetInstanceProcAddr = &vkGetInstanceProcAddr;
    xvici.vulkanCreateInfo = &vici;
    VkInstance vk_instance = VK_NULL_HANDLE;
    VkResult vk_result = VK_SUCCESS;
    XR_CHECK(createVkInstance(g_instance, &xvici, &vk_instance, &vk_result));
    VK_CHECK(vk_result);

    XrVulkanGraphicsDeviceGetInfoKHR xdgi =
        {XR_TYPE_VULKAN_GRAPHICS_DEVICE_GET_INFO_KHR};
    xdgi.systemId = system_id;
    xdgi.vulkanInstance = vk_instance;
    VkPhysicalDevice vk_phys = VK_NULL_HANDLE;
    XR_CHECK(getVkDevice(g_instance, &xdgi, &vk_phys));

    uint32_t qf_count = 0;
    vkGetPhysicalDeviceQueueFamilyProperties(vk_phys, &qf_count, nullptr);
    std::vector<VkQueueFamilyProperties> qfs(qf_count);
    vkGetPhysicalDeviceQueueFamilyProperties(vk_phys, &qf_count, qfs.data());
    uint32_t queue_family = UINT32_MAX;
    for (uint32_t i = 0; i < qf_count; i++)
        if (qfs[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) { queue_family = i; break; }
    if (queue_family == UINT32_MAX)
    {
        std::fprintf(stderr, "No graphics queue family on the XR GPU.\n");
        return 1;
    }

    const float priority = 1.0f;
    VkDeviceQueueCreateInfo dqci = {VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    dqci.queueFamilyIndex = queue_family;
    dqci.queueCount = 1;
    dqci.pQueuePriorities = &priority;
    VkDeviceCreateInfo vdci = {VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    vdci.queueCreateInfoCount = 1;
    vdci.pQueueCreateInfos = &dqci;

    XrVulkanDeviceCreateInfoKHR xvdci = {XR_TYPE_VULKAN_DEVICE_CREATE_INFO_KHR};
    xvdci.systemId = system_id;
    xvdci.pfnGetInstanceProcAddr = &vkGetInstanceProcAddr;
    xvdci.vulkanPhysicalDevice = vk_phys;
    xvdci.vulkanCreateInfo = &vdci;
    VkDevice vk_device = VK_NULL_HANDLE;
    XR_CHECK(createVkDevice(g_instance, &xvdci, &vk_device, &vk_result));
    VK_CHECK(vk_result);

    // ---- Session ----------------------------------------------------------
    XrGraphicsBindingVulkan2KHR binding = {XR_TYPE_GRAPHICS_BINDING_VULKAN2_KHR};
    binding.instance = vk_instance;
    binding.physicalDevice = vk_phys;
    binding.device = vk_device;
    binding.queueFamilyIndex = queue_family;
    binding.queueIndex = 0;

    XrSessionCreateInfo sci = {XR_TYPE_SESSION_CREATE_INFO};
    sci.next = &binding;
    sci.systemId = system_id;
    XrSession session = XR_NULL_HANDLE;
    XR_CHECK(xrCreateSession(g_instance, &sci, &session));

    XrReferenceSpaceCreateInfo rsci = {XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
    rsci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
    rsci.poseInReferenceSpace.orientation.w = 1.0f;
    XrSpace local_space = XR_NULL_HANDLE;
    XR_CHECK(xrCreateReferenceSpace(session, &rsci, &local_space));

    // ---- Actions ----------------------------------------------------------
    const XrPath hand_path[2] = {path("/user/hand/left"),
                                 path("/user/hand/right")};

    XrActionSetCreateInfo asci = {XR_TYPE_ACTION_SET_CREATE_INFO};
    std::strcpy(asci.actionSetName, "drive");
    std::strcpy(asci.localizedActionSetName, "Driving");
    XrActionSet action_set = XR_NULL_HANDLE;
    XR_CHECK(xrCreateActionSet(g_instance, &asci, &action_set));

    auto makeAction = [&](const char* name, const char* localized,
                          XrActionType type) {
        XrActionCreateInfo aci = {XR_TYPE_ACTION_CREATE_INFO};
        aci.actionType = type;
        std::strcpy(aci.actionName, name);
        std::strcpy(aci.localizedActionName, localized);
        aci.countSubactionPaths = 2;
        aci.subactionPaths = hand_path;
        XrAction a = XR_NULL_HANDLE;
        XR_CHECK(xrCreateAction(action_set, &aci, &a));
        return a;
    };
    XrAction act_pose    = makeAction("grip_pose", "Grip pose",
                                      XR_ACTION_TYPE_POSE_INPUT);
    XrAction act_trigger = makeAction("trigger", "Trigger",
                                      XR_ACTION_TYPE_FLOAT_INPUT);
    XrAction act_squeeze = makeAction("squeeze", "Grip",
                                      XR_ACTION_TYPE_FLOAT_INPUT);
    XrAction act_primary = makeAction("primary", "A or X",
                                      XR_ACTION_TYPE_BOOLEAN_INPUT);
    XrAction act_second  = makeAction("secondary", "B or Y",
                                      XR_ACTION_TYPE_BOOLEAN_INPUT);
    XrAction act_stick   = makeAction("stick_click", "Thumbstick click",
                                      XR_ACTION_TYPE_BOOLEAN_INPUT);
    XrAction act_menu    = makeAction("menu", "Menu",
                                      XR_ACTION_TYPE_BOOLEAN_INPUT);

    // Both Quest 3S profiles use the same component names as the Quest 2
    // Touch profile, so one binding list covers all of them.
    auto suggest = [&](const char* profile) {
        struct B { XrAction a; const char* p; };
        const B list[] = {
            {act_pose,    "/user/hand/left/input/grip/pose"},
            {act_pose,    "/user/hand/right/input/grip/pose"},
            {act_trigger, "/user/hand/left/input/trigger/value"},
            {act_trigger, "/user/hand/right/input/trigger/value"},
            {act_squeeze, "/user/hand/left/input/squeeze/value"},
            {act_squeeze, "/user/hand/right/input/squeeze/value"},
            {act_primary, "/user/hand/left/input/x/click"},
            {act_primary, "/user/hand/right/input/a/click"},
            {act_second,  "/user/hand/left/input/y/click"},
            {act_second,  "/user/hand/right/input/b/click"},
            {act_stick,   "/user/hand/left/input/thumbstick/click"},
            {act_stick,   "/user/hand/right/input/thumbstick/click"},
            // Left only: the right-hand system button is reserved.
            {act_menu,    "/user/hand/left/input/menu/click"},
        };
        std::vector<XrActionSuggestedBinding> sb;
        for (const B& b : list)
            sb.push_back({b.a, path(b.p)});
        XrInteractionProfileSuggestedBinding isb =
            {XR_TYPE_INTERACTION_PROFILE_SUGGESTED_BINDING};
        isb.interactionProfile = path(profile);
        isb.suggestedBindings = sb.data();
        isb.countSuggestedBindings = (uint32_t)sb.size();
        XrResult r = xrSuggestInteractionProfileBindings(g_instance, &isb);
        std::printf("Bindings for %s: %s\n", profile,
                    XR_SUCCEEDED(r) ? "ok" : resultName(r));
        return XR_SUCCEEDED(r);
    };
    bool any = suggest("/interaction_profiles/oculus/touch_controller");
    if (have_touch_plus)
        any |= suggest("/interaction_profiles/meta/touch_controller_plus");
    if (!any)
    {
        std::fprintf(stderr, "The runtime accepted no controller profile.\n");
        return 1;
    }

    XrSessionActionSetsAttachInfo attach =
        {XR_TYPE_SESSION_ACTION_SETS_ATTACH_INFO};
    attach.countActionSets = 1;
    attach.actionSets = &action_set;
    XR_CHECK(xrAttachSessionActionSets(session, &attach));

    XrSpace hand_space[2] = {XR_NULL_HANDLE, XR_NULL_HANDLE};
    for (int i = 0; i < 2; i++)
    {
        XrActionSpaceCreateInfo asi = {XR_TYPE_ACTION_SPACE_CREATE_INFO};
        asi.action = act_pose;
        asi.subactionPath = hand_path[i];
        asi.poseInActionSpace.orientation.w = 1.0f;
        XR_CHECK(xrCreateActionSpace(session, &asi, &hand_space[i]));
    }

    // ---- Main loop --------------------------------------------------------
    VRSteering steering;
    XrSessionState state = XR_SESSION_STATE_UNKNOWN;
    bool running = false;
    bool exit_requested = false;
    bool exiting = false;
    std::string last_sig;
    auto last_print = std::chrono::steady_clock::now();
    auto last_frame = last_print;

    std::printf("Waiting for the session to start...\n");
    while (!exiting)
    {
        if (g_quit && running && !exit_requested)
        {
            xrRequestExitSession(session);
            exit_requested = true;
        }
        if (g_quit && !running)
            break;

        // Events.
        XrEventDataBuffer ev = {XR_TYPE_EVENT_DATA_BUFFER};
        while (xrPollEvent(g_instance, &ev) == XR_SUCCESS)
        {
            if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED)
            {
                const auto* sc = (const XrEventDataSessionStateChanged*)&ev;
                state = sc->state;
                std::printf("\nSession state: %s\n", stateName(state));
                if (state == XR_SESSION_STATE_READY)
                {
                    XrSessionBeginInfo sbi = {XR_TYPE_SESSION_BEGIN_INFO};
                    sbi.primaryViewConfigurationType =
                        XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                    XR_CHECK(xrBeginSession(session, &sbi));
                    running = true;
                }
                else if (state == XR_SESSION_STATE_STOPPING)
                {
                    XR_CHECK(xrEndSession(session));
                    running = false;
                    exiting = true;
                }
                else if (state == XR_SESSION_STATE_EXITING ||
                         state == XR_SESSION_STATE_LOSS_PENDING)
                {
                    exiting = true;
                }
            }
            else if (ev.type == XR_TYPE_EVENT_DATA_INTERACTION_PROFILE_CHANGED)
            {
                for (int i = 0; i < 2; i++)
                {
                    XrInteractionProfileState ps =
                        {XR_TYPE_INTERACTION_PROFILE_STATE};
                    char name[XR_MAX_PATH_LENGTH] = "none";
                    if (XR_SUCCEEDED(xrGetCurrentInteractionProfile(
                            session, hand_path[i], &ps)) &&
                        ps.interactionProfile != XR_NULL_PATH)
                    {
                        uint32_t n = 0;
                        xrPathToString(g_instance, ps.interactionProfile,
                                       sizeof(name), &n, name);
                    }
                    std::printf("\nInteraction profile, %s hand: %s\n",
                                i == 0 ? "left" : "right", name);
                }
            }
            else if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING)
            {
                exiting = true;
            }
            ev = {XR_TYPE_EVENT_DATA_BUFFER};
        }
        if (!running)
        {
            struct timespec ts = {0, 20 * 1000 * 1000};
            nanosleep(&ts, nullptr);
            continue;
        }

        // One empty frame per loop: the runtime paces us in xrWaitFrame.
        XrFrameState fs = {XR_TYPE_FRAME_STATE};
        XR_CHECK(xrWaitFrame(session, nullptr, &fs));
        XR_CHECK(xrBeginFrame(session, nullptr));

        VRHandState hand[2] = {};
        const bool focused = state == XR_SESSION_STATE_FOCUSED;
        if (focused)
        {
            XrActiveActionSet active = {action_set, XR_NULL_PATH};
            XrActionsSyncInfo si = {XR_TYPE_ACTIONS_SYNC_INFO};
            si.countActiveActionSets = 1;
            si.activeActionSets = &active;
            XR_CHECK(xrSyncActions(session, &si));

            for (int i = 0; i < 2; i++)
            {
                auto getFloat = [&](XrAction a) {
                    XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO};
                    gi.action = a;
                    gi.subactionPath = hand_path[i];
                    XrActionStateFloat st = {XR_TYPE_ACTION_STATE_FLOAT};
                    XR_CHECK(xrGetActionStateFloat(session, &gi, &st));
                    return st.isActive ? st.currentState : 0.0f;
                };
                auto getBool = [&](XrAction a) {
                    XrActionStateGetInfo gi = {XR_TYPE_ACTION_STATE_GET_INFO};
                    gi.action = a;
                    gi.subactionPath = hand_path[i];
                    XrActionStateBoolean st = {XR_TYPE_ACTION_STATE_BOOLEAN};
                    XR_CHECK(xrGetActionStateBoolean(session, &gi, &st));
                    return st.isActive && st.currentState == XR_TRUE;
                };

                XrSpaceLocation loc = {XR_TYPE_SPACE_LOCATION};
                XR_CHECK(xrLocateSpace(hand_space[i], local_space,
                                       fs.predictedDisplayTime, &loc));
                hand[i].tracked =
                    (loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT)
                    != 0;
                hand[i].position = {loc.pose.position.x, loc.pose.position.y,
                                    loc.pose.position.z};
                hand[i].trigger = getFloat(act_trigger);
                hand[i].grip = getFloat(act_squeeze);
                hand[i].primary = getBool(act_primary);
                hand[i].secondary = getBool(act_second);
                hand[i].thumbstick_click = getBool(act_stick);
                hand[i].menu = getBool(act_menu);
            }
        }

        XrFrameEndInfo fei = {XR_TYPE_FRAME_END_INFO};
        fei.displayTime = fs.predictedDisplayTime;
        fei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        fei.layerCount = 0;
        XR_CHECK(xrEndFrame(session, &fei));

        // Steering and output.
        const auto now = std::chrono::steady_clock::now();
        const float dt =
            std::chrono::duration<float>(now - last_frame).count();
        last_frame = now;
        const VRDriveOutput out = steering.update(dt, hand[0], hand[1]);

        // Whenever a button, trigger or tracking flag changes, print a
        // permanent line, so the history survives the live line below.
        if (focused)
        {
            auto b = [](bool v) { return v ? '#' : '.'; };
            char sig[200];
            std::snprintf(sig, sizeof(sig),
                "tracked L%c R%c | L: trg%c grp%c X%c Y%c stick%c menu%c"
                " | R: trg%c grp%c A%c B%c stick%c",
                b(hand[0].tracked), b(hand[1].tracked),
                b(hand[0].trigger > 0.5f), b(hand[0].grip > 0.5f),
                b(hand[0].primary), b(hand[0].secondary),
                b(hand[0].thumbstick_click), b(hand[0].menu),
                b(hand[1].trigger > 0.5f), b(hand[1].grip > 0.5f),
                b(hand[1].primary), b(hand[1].secondary),
                b(hand[1].thumbstick_click));
            if (last_sig != sig)
            {
                last_sig = sig;
                std::printf("\n%s\n", sig);
            }
        }

        if (now - last_print > std::chrono::milliseconds(100))
        {
            last_print = now;
            std::printf("\r%-9s L(%+.2f %+.2f %+.2f) trg %.2f grp %.2f %c%c%c"
                        " | R(%+.2f %+.2f %+.2f) trg %.2f grp %.2f %c%c%c"
                        " || steer %+.2f accel %.2f %s %s%s%s%s%s%s%s%s   ",
                stateName(state),
                hand[0].position.x, hand[0].position.y, hand[0].position.z,
                hand[0].trigger, hand[0].grip,
                hand[0].primary ? 'X' : '-', hand[0].secondary ? 'Y' : '-',
                hand[0].thumbstick_click ? 'S' : '-',
                hand[1].position.x, hand[1].position.y, hand[1].position.z,
                hand[1].trigger, hand[1].grip,
                hand[1].primary ? 'A' : '-', hand[1].secondary ? 'B' : '-',
                hand[1].thumbstick_click ? 'S' : '-',
                out.steer, out.accel, out.brake ? "BRAKE" : "     ",
                out.wheel_grabbed ? "WHEEL " : "",
                out.nitro ? "nitro " : "", out.fire ? "fire " : "",
                out.drift ? "drift " : "", out.rescue ? "rescue " : "",
                out.look_back ? "look " : "", out.recenter ? "recenter " : "",
                out.pause ? "PAUSE " : "");
            std::fflush(stdout);
        }
    }

    std::printf("\nShutting down.\n");
    for (int i = 0; i < 2; i++)
        xrDestroySpace(hand_space[i]);
    xrDestroySpace(local_space);
    xrDestroySession(session);
    xrDestroyInstance(g_instance);
    vkDestroyDevice(vk_device, nullptr);
    vkDestroyInstance(vk_instance, nullptr);
    return 0;
}
