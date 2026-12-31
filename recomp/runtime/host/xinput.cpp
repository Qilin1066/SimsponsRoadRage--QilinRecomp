// XInput (the XPP library: the Xbox's controller ports), replaced natively
// over platform::Input (SDL3's gamepads, and the keyboard on port 1).
//
// From GBTGhoulies--QilinRecomp's, against this game's XDK 4034 build of the
// library. XbSymbolDatabase finds XPP's functions by signature and files
// them under XAPILIB (the USA build's scan: g_DeviceType_Gamepad 0x1B021C,
// XInitDevices 0x1B0447, XGetDevices 0x1B0F81, XGetDeviceChanges 0x1B0FA3,
// XInputOpen 0x1B6837, XInputClose 0x1B68AC, XInputGetState 0x1B68B8,
// XInputSetState 0x1B6929, XMountMUA 0x1B1463, XUnmountMU 0x1B1572, all in
// the XPP section); every one's `ret n` was checked against the stdcall
// argument bytes below. The game reaches XInitDevices through the library's
// jump at 0x1B0F7C (from 0x11779B), which is registered too.
//
// The game's input code: 0x117530 (each frame) asks XGetDevices which ports
// hold a gamepad, opens new ones (XInputOpen, slot 0, no polling
// parameters) and closes removed ones; 0x117010 reads an open port
// (XInputGetState) and sends rumble (XInputSetState with no event, after its
// last request's status has left ERROR_IO_PENDING). XINPUT_STATE and
// XINPUT_FEEDBACK are laid out as in later XDKs (4034's XInputSetState puts
// the report's header at +0x40 and the motors at +0x42). The game also
// asks about memory units (XGetDevices and XGetDeviceChanges with
// g_DeviceType_MU, from its save code at 0x4D1E0, 0x765C0, 0x7D4C0 and
// 0x94EB0, which mounts with XMountMUA): none is ever plugged in, so for a
// device type that isn't the gamepad's it answers what the console does
// with nothing in the slots: no devices and no changes.
#include <array>
#include <string>
#include <unordered_map>

#include "hit_and_run_build.hpp"
#include "hit_and_run_usa_build.hpp"
#include "host.hpp"
#include "input.hpp"
#include "sched.hpp"
#include "strf.hpp"

namespace qilin::host {
namespace {

uint32_t g_gamepad = 0;         // XDEVICE_TYPE_GAMEPAD: the library's descriptor (g_DeviceType_Gamepad)
uint32_t g_set_last_error = 0;  // XAPI's SetLastError, lifted
constexpr uint32_t kHandleBase = 0x58490000;
constexpr uint32_t kErrorSuccess = 0, kErrorInvalidDrive = 15, kErrorSharingViolation = 32, kErrorIoPending = 997,
                   kErrorDeviceNotConnected = 1167;
constexpr uint32_t kErrorInvalidHandle = 6, kErrorInvalidParameter = 87;

platform::Input* g_input = nullptr;

struct OpenController {
    uint32_t port;
    uint64_t connection;
    uint32_t packet = 0;  // XINPUT_STATE.dwPacketNumber: steps when the state changes
    platform::PadState last;
};
struct Connection {
    uint64_t source = 0;
    uint64_t generation = 0;
    uint64_t reported = 0;
};
std::array<Connection, platform::Input::kPorts> g_connections;
std::unordered_map<uint32_t, OpenController> g_open;
std::array<uint32_t, platform::Input::kPorts> g_last_handle;
uint32_t g_next_handle = kHandleBase;

rt::Mem mem(const rt::Context& c) { return rt::Mem{c.mem, c.mem_size}; }
void st(const rt::Context& c, uint32_t a, uint32_t v) { rt::st32(mem(c), a, v, 0); }

uint64_t connection_id(uint32_t port) {
    uint64_t source = scripted_connection_id(port);
    if (!source && g_input) source = g_input->connection_id(port);
    Connection& slot = g_connections[port];
    if (source != slot.source) {
        slot.source = source;
        ++slot.generation;
    }
    return source ? slot.generation : 0;
}

OpenController* controller_handle(uint32_t handle) {
    const auto it = g_open.find(handle);
    return it == g_open.end() ? nullptr : &it->second;
}

// VOID XInitDevices(DWORD dwPreallocTypeCount, PXDEVICE_PREALLOC_TYPE PreallocTypes):
// starts the USB stack and reserves handles for the device types listed.
void x_init_devices(rt::Context& c) {
    // Preallocation needs no USB resources when a device type is absent.
    ret(c, c.eax, 8);
}

// DWORD XGetDevices(PXPP_DEVICE_TYPE DeviceType): a bitmap of the ports with
// a device of that type. What it reports is where XGetDeviceChanges counts from.
void x_get_devices(rt::Context& c) {
    if (arg(c, 0) != g_gamepad) return ret(c, 0, 4);  // a memory unit or a voice device: none plugged in
    uint32_t present = 0;
    for (uint32_t port = 0; port < g_connections.size(); ++port) {
        const uint64_t now = connection_id(port);
        uint64_t& reported = g_connections[port].reported;
        // Snapshot-only callers need to see the removal before they will
        // close the old handle and open the replacement on a later poll.
        reported = reported && now != reported ? 0 : now;
        if (reported) present |= 1u << port;
    }
    ret(c, present, 4);
}

// BOOL XGetDeviceChanges(PXPP_DEVICE_TYPE DeviceType, PDWORD pdwInsertions,
//     PDWORD pdwRemovals): what was plugged in or removed since the last call.
void x_get_device_changes(rt::Context& c) {
    const uint32_t added = arg(c, 1), removed = arg(c, 2);
    if (!added || !removed) return ret(c, 0, 12);
    if (arg(c, 0) != g_gamepad) {
        st(c, added, 0);
        st(c, removed, 0);
        return ret(c, 0, 12);
    }
    uint32_t insertions = 0, removals = 0;
    for (uint32_t port = 0; port < g_connections.size(); ++port) {
        const uint64_t now = connection_id(port);
        uint64_t& reported = g_connections[port].reported;
        if (now == reported) continue;
        // XGetDeviceChanges sets both bits when another device takes the
        // port before the game checks again (Crash 0x2B2C3D).
        if (now) insertions |= 1u << port;
        if (reported) removals |= 1u << port;
        reported = now;
    }
    st(c, added, insertions);
    st(c, removed, removals);
    ret(c, (insertions | removals) ? 1 : 0, 12);
}

// HANDLE XInputOpen(PXPP_DEVICE_TYPE DeviceType, DWORD dwPort, DWORD dwSlot,
//     PXINPUT_POLLING_PARAMETERS pPollingParameters): a handle to the
// controller in a port (dwSlot is for devices plugged into a controller,
// XDEVICE_NO_SLOT here), or NULL with ERROR_DEVICE_NOT_CONNECTED.
void x_input_open(rt::Context& c) {
    const uint32_t port = arg(c, 1), slot = arg(c, 2), polling = arg(c, 3);
    const auto fail = [&](uint32_t error) {
        call_guest(c, g_set_last_error, {error});
        ret(c, 0, 16);
    };
    if (arg(c, 0) != g_gamepad || slot != 0 || port >= g_connections.size()) {
        fail(kErrorDeviceNotConnected);
        return;
    }
    const uint64_t connection = connection_id(port);
    if (!connection) {
        fail(kErrorDeviceNotConnected);
        return;
    }
    const OpenController* previous = controller_handle(g_last_handle[port]);
    if (previous && previous->connection == connection) {
        fail(kErrorSharingViolation);
        return;
    }
    // XINPUT_POLLING_PARAMETERS { fAutoPoll:1, fInterruptOut:1, ...,
    // bInputInterval, bOutputInterval }: with fAutoPoll, the state read is the
    // host's live sample whatever the intervals. Without it the title reads
    // the controller through XInputPoll, which the runtime doesn't provide:
    // the console accepts that open, so refusing it would leave the port
    // silently dead; it stops the runtime, named, instead.
    if (polling && !(rt::ld8(mem(c), polling, 0) & 1u)) {
        static std::string why;
        why = strf("XInputOpen: polling parameters without fAutoPoll (port %u; XInputPoll) aren't modelled yet", port);
        rt::trap(0, why.c_str());
    }
    const uint32_t handle = g_next_handle++;
    g_open.emplace(handle, OpenController{port, connection, 0, {}});
    g_last_handle[port] = handle;
    ret(c, handle, 16);
}

// VOID XInputClose(HANDLE hDevice). Rumble stops with it, as the device's
// state is cleared on the console.
void x_input_close(rt::Context& c) {
    const uint32_t handle = arg(c, 0);
    if (const OpenController* pad = controller_handle(handle)) {
        if (g_input && pad->connection == connection_id(pad->port)) g_input->rumble(pad->port, 0, 0);
        if (g_last_handle[pad->port] == handle) g_last_handle[pad->port] = 0;
        g_open.erase(handle);
    }
    ret(c, c.eax, 4);
}

// DWORD XInputGetState(HANDLE hDevice, PXINPUT_STATE pState): the
// controller's state as XINPUT_STATE { dwPacketNumber; XINPUT_GAMEPAD
// { wButtons; bAnalogButtons[8]; sThumbLX, sThumbLY, sThumbRX, sThumbRY } },
// or ERROR_DEVICE_NOT_CONNECTED once it's been removed.
void x_input_get_state(rt::Context& c) {
    OpenController* pad = controller_handle(arg(c, 0));
    if (!pad) return ret(c, kErrorInvalidHandle, 8);
    const uint32_t out = arg(c, 1);
    if (!out) return ret(c, kErrorInvalidParameter, 8);
    if (pad->connection != connection_id(pad->port)) return ret(c, kErrorDeviceNotConnected, 8);
    const platform::PadState s = with_script(pad->port, g_input ? g_input->state(pad->port) : platform::PadState{});
    if (!s.connected) return ret(c, kErrorDeviceNotConnected, 8);
    if (s != pad->last) {
        ++pad->packet;
        pad->last = s;
    }
    const rt::Mem m = mem(c);
    rt::st32(m, out, pad->packet, 0);
    rt::st16(m, out + 4, s.buttons, 0);
    for (uint32_t i = 0; i < 8; ++i) rt::st8(m, out + 6 + i, s.analog[i], 0);
    for (uint32_t i = 0; i < 4; ++i) rt::st16(m, out + 14 + 2 * i, uint16_t(s.thumbs[i]), 0);
    ret(c, kErrorSuccess, 8);
}

// DWORD XInputSetState(HANDLE hDevice, PXINPUT_FEEDBACK pFeedback): rumble,
// sent to the controller asynchronously. XINPUT_FEEDBACK is a header {
// dwStatus, hEvent, Reserved[58] } and XINPUT_RUMBLE { wLeftMotorSpeed,
// wRightMotorSpeed } at +0x42. The original returns ERROR_IO_PENDING and
// later sets dwStatus and signals hEvent; here the rumble is sent at once,
// so the request is complete as it returns.
void x_input_set_state(rt::Context& c) {
    const uint32_t fb = arg(c, 1);
    if (!fb) return ret(c, kErrorInvalidParameter, 8);
    const OpenController* pad = controller_handle(arg(c, 0));
    if (!pad) {
        st(c, fb, kErrorInvalidHandle);
        return ret(c, kErrorInvalidHandle, 8);
    }
    if (pad->connection != connection_id(pad->port)) {
        st(c, fb, kErrorDeviceNotConnected);
        return ret(c, kErrorDeviceNotConnected, 8);
    }
    const uint32_t event = rt::ld32(mem(c), fb + 4, 0);
    if (g_input) g_input->rumble(pad->port, rt::ld16(mem(c), fb + 0x42, 0), rt::ld16(mem(c), fb + 0x44, 0));
    st(c, fb, kErrorSuccess);
    if (event) sched::signal_event_handle(event);
    ret(c, kErrorIoPending, 8);
}

// DWORD XMountMUA(DWORD dwPort, DWORD dwSlot, PCHAR pchDrive) and
// DWORD XUnmountMU(DWORD dwPort, DWORD dwSlot): a memory unit. None is ever
// plugged in (XGetDevices), and the game mounts only what it was told of
// (0x94EB0), so these answer as the console does for an empty slot.
void x_mount_mu(rt::Context& c) {
    const uint32_t drive = arg(c, 2);
    if (drive) rt::st8(mem(c), drive, 0, 0);
    ret(c, kErrorDeviceNotConnected, 12);
}
void x_unmount_mu(rt::Context& c) { ret(c, kErrorInvalidDrive, 8); }

}  // namespace

void register_crash_tag_team_racing_xinput(platform::Input* input) {
    // VU-065 uses the same XInput ABI and reads scripted ports in headless mode.
    g_input = input;
    g_gamepad = 0x2B1B54;
    g_set_last_error = 0x11D84C;
    register_hle(0x2B2BDC, "XInitDevices", x_init_devices);  // public jump to the implementation
    register_hle(0x2B2013, "XInitDevices", x_init_devices);
    register_hle(0x2B2BE1, "XGetDevices", x_get_devices);
    register_hle(0x2B2C03, "XGetDeviceChanges", x_get_device_changes);
    register_hle(0x2B2AB2, "XInputOpen", x_input_open);
    register_hle(0x2B2B08, "XInputClose", x_input_close);
    register_hle(0x2B2B14, "XInputGetState", x_input_get_state);
    register_hle(0x2B2B87, "XInputSetState", x_input_set_state);
    register_hle(0x2B3125, "XMountMUA", x_mount_mu);
    register_hle(0x2B3257, "XUnmountMU", x_unmount_mu);
}

void register_hit_and_run_xinput(platform::Input* input) {
    using namespace hit_and_run;
    g_input = input;
    g_gamepad = kXppGamepad;
    g_set_last_error = kXapiSetLastError;
    register_hle(kXInitDevicesJump, "XInitDevices", x_init_devices);
    register_hle(kXInitDevices, "XInitDevices", x_init_devices);
    register_hle(kXGetDevices, "XGetDevices", x_get_devices);
    register_hle(kXGetDeviceChanges, "XGetDeviceChanges", x_get_device_changes);
    register_hle(kXInputOpen, "XInputOpen", x_input_open);
    register_hle(kXInputClose, "XInputClose", x_input_close);
    register_hle(kXInputGetState, "XInputGetState", x_input_get_state);
    register_hle(kXInputSetState, "XInputSetState", x_input_set_state);
    register_hle(kXMountMuA, "XMountMUA", x_mount_mu);
    register_hle(kXUnmountMu, "XUnmountMU", x_unmount_mu);
}

void register_hit_and_run_usa_xinput(platform::Input* input) {
    using namespace hit_and_run_usa;
    g_input = input;
    g_gamepad = kXppGamepad;
    g_set_last_error = kXapiSetLastError;
    register_hle(kXInitDevicesJump, "XInitDevices", x_init_devices);
    register_hle(kXInitDevices, "XInitDevices", x_init_devices);
    register_hle(kXGetDevices, "XGetDevices", x_get_devices);
    register_hle(kXGetDeviceChanges, "XGetDeviceChanges", x_get_device_changes);
    register_hle(kXInputOpen, "XInputOpen", x_input_open);
    register_hle(kXInputClose, "XInputClose", x_input_close);
    register_hle(kXInputGetState, "XInputGetState", x_input_get_state);
    register_hle(kXInputSetState, "XInputSetState", x_input_set_state);
    register_hle(kXMountMuA, "XMountMUA", x_mount_mu);
    register_hle(kXUnmountMu, "XUnmountMU", x_unmount_mu);
}

void register_dark_summit_xinput(platform::Input* input) {
    g_input = input;
    g_gamepad = 0x1B309C;
    g_set_last_error = 0x086AFE;
    register_hle(0x1B3DFC, "XInitDevices", x_init_devices);  // jump to the public entry
    register_hle(0x1B32C7, "XInitDevices", x_init_devices);
    register_hle(0x1B3E01, "XGetDevices", x_get_devices);
    register_hle(0x1B964A, "XInputOpen", x_input_open);
    register_hle(0x1B96BF, "XInputClose", x_input_close);
    register_hle(0x1B96CB, "XInputGetState", x_input_get_state);
    register_hle(0x1B973C, "XInputSetState", x_input_set_state);
    register_hle(0x1B4276, "XMountMUA", x_mount_mu);
    register_hle(0x1B4385, "XUnmountMU", x_unmount_mu);
}

void register_road_rage_e3_xinput(platform::Input* input) {
    g_input = input;
    g_gamepad = 0x57BC40;
    g_set_last_error = 0x44F8A2;
    register_hle(0x535F1A, "XInitDevices", x_init_devices);  // jump to the public entry
    register_hle(0x5350C8, "XInitDevices", x_init_devices);
    register_hle(0x535F1F, "XGetDevices", x_get_devices);
    register_hle(0x535DD1, "XInputOpen", x_input_open);
    register_hle(0x535E45, "XInputClose", x_input_close);
    register_hle(0x535E51, "XInputGetState", x_input_get_state);
    register_hle(0x535EC1, "XInputSetState", x_input_set_state);
}

void register_scarface_xinput(platform::Input* input) {
    g_input = input;
    g_gamepad = 0x3955B4;
    g_set_last_error = 0x234B6F;
    register_hle(0x39663C, "XInitDevices", x_init_devices);  // public jump to the implementation
    register_hle(0x395A73, "XInitDevices", x_init_devices);
    register_hle(0x396641, "XGetDevices", x_get_devices);
    register_hle(0x396663, "XGetDeviceChanges", x_get_device_changes);
    register_hle(0x396512, "XInputOpen", x_input_open);
    register_hle(0x396568, "XInputClose", x_input_close);
    register_hle(0x396574, "XInputGetState", x_input_get_state);
    register_hle(0x3965E7, "XInputSetState", x_input_set_state);
    register_hle(0x396B85, "XMountMUA", x_mount_mu);
    register_hle(0x396CB7, "XUnmountMU", x_unmount_mu);
}

void register_xinput(platform::Input* input) {
    g_input = input;
    auto symbol = [](const char* name) {
        const XdkSymbol* s = xdk_symbol(name);
        if (!s) {
            static std::string why;
            why = strf("the controller library's %s isn't among this build's XDK symbols", name);
            rt::trap(0, why.c_str());
        }
        return s->address;
    };
    g_gamepad = symbol("g_DeviceType_Gamepad");
    g_set_last_error = symbol("SetLastError");
    register_hle(build_address("XInitDevices jump"), "XInitDevices", x_init_devices);  // the library's jump to it, which the game calls (0x11779B)
    register_hle(symbol("XInitDevices"), "XInitDevices", x_init_devices);
    register_hle(symbol("XGetDevices"), "XGetDevices", x_get_devices);
    register_hle(symbol("XGetDeviceChanges"), "XGetDeviceChanges", x_get_device_changes);
    register_hle(symbol("XInputOpen"), "XInputOpen", x_input_open);
    register_hle(symbol("XInputClose"), "XInputClose", x_input_close);
    register_hle(symbol("XInputGetState"), "XInputGetState", x_input_get_state);
    register_hle(symbol("XInputSetState"), "XInputSetState", x_input_set_state);
    register_hle(symbol("XMountMUA"), "XMountMUA", x_mount_mu);
    register_hle(symbol("XUnmountMU"), "XUnmountMU", x_unmount_mu);
}

}  // namespace qilin::host
