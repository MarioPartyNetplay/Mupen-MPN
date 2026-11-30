/*
 * Rosalie's Mupen GUI - https://github.com/Rosalie241/RMG
 *  Copyright (C) 2020-2025 Rosalie Wanders <rosalie@mailbox.org>
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License version 3.
 *  You should have received a copy of the GNU General Public License
 *  along with this program. If not, see <https://www.gnu.org/licenses/>.
 */
#define INPUT_PLUGIN_API_VERSION 0x020100

#define M64P_PLUGIN_PROTOTYPES 1
#include <RMG-Core/m64p/api/m64p_common.h>
#include <RMG-Core/m64p/api/m64p_plugin.h>
#include <RMG-Core/m64p/api/m64p_custom.h>
#include <RMG-Core/m64p/api/m64p_types.h>

#include <RMG-Core/Settings.hpp>
#include <RMG-Core/Netplay.hpp>
#include <libusb.h>

#include "UserInterface/MainDialog.hpp"

#include <QDialogButtonBox>
#include <QPushButton>
#include <QSizePolicy>

#include <atomic>
#include <chrono>
#include <thread>
#include <array>
#include <mutex>

//
// Local Defines
//

#define NUM_CONTROLLERS    4
#define N64_AXIS_PEAK      85

#define GCA_VENDOR_ID  0x057e
#define GCA_PRODUCT_ID 0x0337

#define GCA_ENDPOINT_IN  0x81
#define GCA_ENDPOINT_OUT 0x02

#define GCA_COMMAND_POLL 0x13

#define GCA_IS_WAVEBIRD_MASK 1 << 5
#define GCA_IS_WIRED_GC_CONTROLLER_MASK 1 << 4

//
// Local Structures
//

struct SettingsProfile
{
    double DeadzoneValue = 0.09;
    double SensitivityValue = 1.0;

    double TriggerTreshold = 0.5;
    double CButtonTreshold = 0.4;

    bool SwapZL = false;
};

struct GameCubeAdapterControllerState
{
    uint8_t Status;

    union
    {
        uint8_t Buttons1;
        struct
        {
            bool A : 1;
            bool B : 1;
            bool X : 1;
            bool Y : 1;

            bool DpadLeft  : 1;
            bool DpadRight : 1;
            bool DpadDown  : 1;
            bool DpadUp    : 1;
        };
    };
    

    union
    {
        uint8_t Buttons2;
        struct
        {
            bool Start : 1;
            bool Z : 1;
            bool R : 1;
            bool L : 1;
        };
    };

    uint8_t LeftStickX;
    uint8_t LeftStickY;
    uint8_t RightStickX;
    uint8_t RightStickY;

    uint8_t LeftTrigger;
    uint8_t RightTrigger;
};

//
// Local variables
//

// libusb variables
static bool l_UsbInitialized = false;

// GCA variables
static libusb_device_handle* l_DeviceHandle = nullptr;
static std::atomic<bool> l_PollThreadRunning;
static std::atomic<bool> l_PolledState;
static std::mutex l_ControllerStateMutex;
static std::array<GameCubeAdapterControllerState, 4> l_ControllerState;
static std::thread l_PollThread;
static SettingsProfile l_Settings = {0};

// Embedded netplay synchronization state
static bool l_EmbeddedNetplayLocalSubmitted = false;
static bool l_EmbeddedNetplayFrameAdvanced = false;
static int l_EmbeddedNetplayLastControl = -1;
static uint32_t l_EmbeddedNetplaySyncedState[NUM_CONTROLLERS] = {0};

static void (*l_DebugCallback)(void *, int, const char *) = nullptr;
static void *l_DebugCallContext                           = nullptr;

//
// Custom Internal Plugin Functions
//

void PluginDebugMessage(int level, std::string message)
{
    if (l_DebugCallback == nullptr)
    {
        return;
    }

    l_DebugCallback(l_DebugCallContext, level, message.c_str());
}

//
// Internal Functions
//

static bool usb_init(void)
{
    std::string debugMessage;

    int ret = libusb_init(nullptr);
    if (ret != LIBUSB_SUCCESS)
    {
        debugMessage = "usb_init(): failed to initialize libusb: ";
        debugMessage += libusb_error_name(ret);
        PluginDebugMessage(M64MSG_ERROR, debugMessage);
        return false;
    }

    l_UsbInitialized = true;
    return true;
}

static void usb_quit(void)
{
    if (l_UsbInitialized)
    {
        libusb_exit(nullptr);
        l_UsbInitialized = false;
    }
}

static void gca_reset_state(void)
{
    l_ControllerStateMutex.lock();
    l_ControllerState = {0};
    l_ControllerStateMutex.unlock();
}

static bool gca_controller_connected(uint8_t status)
{
    return (status & (GCA_IS_WAVEBIRD_MASK | GCA_IS_WIRED_GC_CONTROLLER_MASK)) != 0;
}

static bool gca_open_device(void)
{
    std::string debugMessage;
    int ret;

    gca_reset_state();

    // attempt open device
    l_DeviceHandle = libusb_open_device_with_vid_pid(nullptr, GCA_VENDOR_ID, GCA_PRODUCT_ID);
    if (l_DeviceHandle == nullptr)
    {
        return false;
    }

    // according to dolphin, this makes
    // the Nyko-brand adapters work
    libusb_control_transfer(l_DeviceHandle, 0x21, 11, 0x0001, 0, nullptr, 0, 1000);

    // only detach kernel driver when required
    if (libusb_kernel_driver_active(l_DeviceHandle, 0) == 1)
    {
        ret = libusb_detach_kernel_driver(l_DeviceHandle, 0);
        if (ret != LIBUSB_SUCCESS)
        {
            libusb_close(l_DeviceHandle);
            l_DeviceHandle = nullptr;
            debugMessage = "gca_open_device(): failed to detach kernel driver: ";
            debugMessage += libusb_error_name(ret);
            PluginDebugMessage(M64MSG_ERROR, debugMessage);
            return false;
        }
    }

    ret = libusb_claim_interface(l_DeviceHandle, 0);
    if (ret != LIBUSB_SUCCESS)
    {
        libusb_close(l_DeviceHandle);
        l_DeviceHandle = nullptr;
        debugMessage = "gca_open_device(): failed to claim interface: ";
        debugMessage += libusb_error_name(ret);
        PluginDebugMessage(M64MSG_ERROR, debugMessage);
        return false;
    }

    // attempt to begin polling
    uint8_t cmd = GCA_COMMAND_POLL;
    ret = libusb_interrupt_transfer(l_DeviceHandle, GCA_ENDPOINT_OUT, &cmd, sizeof(cmd), nullptr, 16);
    if (ret != LIBUSB_SUCCESS)
    {
        libusb_release_interface(l_DeviceHandle, 0);
        libusb_close(l_DeviceHandle);
        l_DeviceHandle = nullptr;
        debugMessage = "gca_open_device(): failed to send polling cmd: ";
        debugMessage += libusb_error_name(ret);
        PluginDebugMessage(M64MSG_ERROR, debugMessage);
        return false;
    }

    debugMessage = "gca_open_device(): successfully opened adapter";
    PluginDebugMessage(M64MSG_INFO, debugMessage);
    return true;
}

static void gca_close_device(void)
{
    if (l_DeviceHandle != nullptr)
    {
        libusb_release_interface(l_DeviceHandle, 0);
        libusb_close(l_DeviceHandle);
        l_DeviceHandle = nullptr;
    }
}

static bool gca_device_lost(int usbError)
{
    return usbError == LIBUSB_ERROR_NO_DEVICE ||
           usbError == LIBUSB_ERROR_IO ||
           usbError == LIBUSB_ERROR_PIPE ||
           usbError == LIBUSB_ERROR_NOT_FOUND ||
           usbError == LIBUSB_ERROR_ACCESS ||
           usbError == LIBUSB_ERROR_OTHER;
}

static void gca_poll_thread(void)
{
    uint8_t readBuf[37] = {0};
    int transferred = 0;
    int ret;
    int offset;
    std::array<GameCubeAdapterControllerState, 4> state;
    std::string debugMessage;

    while (l_PollThreadRunning.load(std::memory_order_relaxed))
    {
        if (l_DeviceHandle == nullptr)
        {
            if (!gca_open_device())
            {
                l_PolledState.store(true, std::memory_order_relaxed);
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
                continue;
            }
        }

        ret = libusb_interrupt_transfer(l_DeviceHandle, GCA_ENDPOINT_IN, readBuf, sizeof(readBuf), &transferred, 16);
        if (gca_device_lost(ret))
        {
            debugMessage = "gca_poll_thread(): adapter disconnected, waiting to reconnect";
            PluginDebugMessage(M64MSG_WARNING, debugMessage);

            gca_reset_state();
            gca_close_device();
            l_PolledState.store(true, std::memory_order_relaxed);
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            continue;
        }
        else if (ret != LIBUSB_SUCCESS || transferred != sizeof(readBuf))
        {
            debugMessage = "gca_poll_thread(): failed to retrieve input buffer: ";
            debugMessage += libusb_error_name(ret);
            PluginDebugMessage(M64MSG_WARNING, debugMessage);
            continue;
        }

        for (int i = 0; i < NUM_CONTROLLERS; i++)
        {
            offset = (i * 9);
            state[i].Status       = readBuf[offset + 1];
            state[i].Buttons1     = readBuf[offset + 2];
            state[i].Buttons2     = readBuf[offset + 3];
            state[i].LeftStickX   = readBuf[offset + 4];
            state[i].LeftStickY   = readBuf[offset + 5];
            state[i].RightStickX  = readBuf[offset + 6];
            state[i].RightStickY  = readBuf[offset + 7];
            state[i].LeftTrigger  = readBuf[offset + 8];
            state[i].RightTrigger = readBuf[offset + 9];
        }

        l_ControllerStateMutex.lock();
        l_ControllerState = state;
        l_ControllerStateMutex.unlock();

        l_PolledState.store(true, std::memory_order_relaxed);

        // poll every 1ms
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
}

static void load_settings(void)
{
    l_Settings.DeadzoneValue = static_cast<double>(CoreSettingsGetIntValue(SettingsID::GCAInput_Deadzone)) / 100.0;
    l_Settings.SensitivityValue = static_cast<double>(CoreSettingsGetIntValue(SettingsID::GCAInput_Sensitivity)) / 100.0;
    l_Settings.CButtonTreshold = static_cast<double>(CoreSettingsGetIntValue(SettingsID::GCAInput_CButtonTreshold)) / 100.0;
    l_Settings.TriggerTreshold = static_cast<double>(CoreSettingsGetIntValue(SettingsID::GCAInput_TriggerTreshold)) / 100.0;
    l_Settings.SwapZL = CoreSettingsGetBoolValue(SettingsID::GCAInput_SwapZL);
}

static double apply_deadzone(const double input, const double deadzone)
{
    const double inputAbsolute = std::abs(input) / INT8_MAX;

    if (inputAbsolute <= deadzone)
    {
        return 0;
    }

    return input;
}

static void fillLocalKeysFromGCState(int control, BUTTONS* keys)
{
    keys->Value = 0;

    l_ControllerStateMutex.lock();
    GameCubeAdapterControllerState state = l_ControllerState[control];
    l_ControllerStateMutex.unlock();

    if (!gca_controller_connected(state.Status))
    {
        return;
    }

    keys->A_BUTTON = state.A;
    keys->B_BUTTON = state.B;
    keys->START_BUTTON = state.Start;
    keys->L_DPAD = state.DpadLeft;
    keys->R_DPAD = state.DpadRight;
    keys->D_DPAD = state.DpadDown;
    keys->U_DPAD = state.DpadUp;

    const int triggerTreshold = INT8_MAX * l_Settings.TriggerTreshold;
    const int cStickTreshold  = INT8_MAX * l_Settings.CButtonTreshold;
    const int8_t cX = static_cast<int8_t>(state.RightStickX + 128);
    const int8_t cY = static_cast<int8_t>(state.RightStickY + 128);

    keys->R_TRIG = state.RightTrigger > triggerTreshold;
    keys->L_TRIG = l_Settings.SwapZL ? state.Z : (state.LeftTrigger > triggerTreshold);
    keys->Z_TRIG = l_Settings.SwapZL ? (state.LeftTrigger > triggerTreshold) : state.Z;

    keys->L_CBUTTON = cX < -cStickTreshold;
    keys->R_CBUTTON = cX > cStickTreshold;
    keys->U_CBUTTON = cY > cStickTreshold;
    keys->D_CBUTTON = cY < -cStickTreshold;

    const int8_t x = static_cast<int8_t>(state.LeftStickX + 128);
    const int8_t y = static_cast<int8_t>(state.LeftStickY + 128);

    double modX = (static_cast<double>(x) / static_cast<double>(INT8_MAX)) * N64_AXIS_PEAK * l_Settings.SensitivityValue;
    double modY = (static_cast<double>(y) / static_cast<double>(INT8_MAX)) * N64_AXIS_PEAK * l_Settings.SensitivityValue;

    modX = apply_deadzone(modX, l_Settings.DeadzoneValue);
    modY = apply_deadzone(modY, l_Settings.DeadzoneValue);

    keys->X_AXIS = static_cast<int>(modX);
    keys->Y_AXIS = static_cast<int>(modY);
}

static bool gca_port_has_live_input(int control)
{
    if (control < 0 || control >= NUM_CONTROLLERS)
    {
        return false;
    }

    std::lock_guard<std::mutex> lock(l_ControllerStateMutex);
    return gca_controller_connected(l_ControllerState[control].Status);
}

static int l_EmbeddedNetplayBoundGcaPort = -1;

static int resolve_embedded_netplay_local_gca_port(void)
{
    // Prefer the assigned local slot when that adapter port has a controller.
    const int localSlot = CoreGetEmbeddedNetplayLocalPlayerSlot();
    if (gca_port_has_live_input(localSlot))
    {
        l_EmbeddedNetplayBoundGcaPort = localSlot;
        return localSlot;
    }

    // Stay on the port that was already feeding this player so an unplug
    // and replug resumes there instead of jumping to a different pad.
    if (l_EmbeddedNetplayBoundGcaPort >= 0 &&
        gca_port_has_live_input(l_EmbeddedNetplayBoundGcaPort))
    {
        return l_EmbeddedNetplayBoundGcaPort;
    }

    if (gca_port_has_live_input(0))
    {
        l_EmbeddedNetplayBoundGcaPort = 0;
        return 0;
    }

    for (int i = 0; i < NUM_CONTROLLERS; i++)
    {
        if (gca_port_has_live_input(i))
        {
            l_EmbeddedNetplayBoundGcaPort = i;
            return i;
        }
    }

    if (l_EmbeddedNetplayBoundGcaPort >= 0)
    {
        return l_EmbeddedNetplayBoundGcaPort;
    }
    if (localSlot >= 0 && localSlot < NUM_CONTROLLERS)
    {
        return localSlot;
    }
    return 0;
}

static void advanceEmbeddedNetplayFrameIfNeeded(void)
{
    if (l_EmbeddedNetplayFrameAdvanced)
    {
        return;
    }

    int throttleMs = 1;
    bool advanced = CoreAdvanceEmbeddedNetplayFrame();
    while (!advanced && CoreIsEmbeddedNetplayActive())
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(throttleMs));
        throttleMs = std::min(16, throttleMs + 1);
        advanced = CoreAdvanceEmbeddedNetplayFrame();
    }

    if (advanced)
    {
        for (int i = 0; i < NUM_CONTROLLERS; i++)
        {
            l_EmbeddedNetplaySyncedState[i] = CoreGetEmbeddedNetplayFrameInput(i);
        }
        l_EmbeddedNetplayFrameAdvanced = true;
    }
}

//
// Basic Plugin Functions
//

EXPORT m64p_error CALL PluginStartup(m64p_dynlib_handle CoreLibHandle, void *Context, void (*DebugCallback)(void *, int, const char *))
{
    // setup debug callback
    l_DebugCallback    = DebugCallback;
    l_DebugCallContext = Context;

    if (!usb_init())
    {
        return M64ERR_SYSTEM_FAIL;
    }

    load_settings();
    return M64ERR_SUCCESS;
}

EXPORT m64p_error CALL PluginShutdown(void)
{
    // clear debug callback
    l_DebugCallback    = nullptr;
    l_DebugCallContext = nullptr;

    usb_quit();

    return M64ERR_SUCCESS;
}

EXPORT m64p_error CALL PluginGetVersion(m64p_plugin_type *pluginType, int *pluginVersion, 
    int *apiVersion, const char **pluginNamePtr, int *capabilities)
{
    if (pluginType != nullptr)
    {
        *pluginType = M64PLUGIN_INPUT;
    }

    if (pluginVersion != nullptr)
    {
        *pluginVersion = 0x010000;
    }

    if (apiVersion != nullptr)
    {
        *apiVersion = INPUT_PLUGIN_API_VERSION;
    }

    if (pluginNamePtr != nullptr)
    {
        *pluginNamePtr = "Nintendo GameCube Controller Adapter (USB)";
    }

    if (capabilities != nullptr)
    {
        *capabilities = 0;
    }

    return M64ERR_SUCCESS;
}

//
// Custom Plugin Functions
//

EXPORT m64p_error CALL PluginConfig(void* parent)
{
    UserInterface::MainDialog dialog((QWidget*)parent);
    dialog.exec();

    // re-load settings
    load_settings();

    return M64ERR_SUCCESS;
}

EXPORT m64p_error CALL PluginConfigEmbed(void* parent, void** outWidget)
{
    if (outWidget == nullptr)
    {
        return M64ERR_INPUT_ASSERT;
    }

    auto* dialog = new UserInterface::MainDialog(static_cast<QWidget*>(parent));
    dialog->setWindowFlags(Qt::Widget);
    dialog->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    if (auto* buttonBox = dialog->findChild<QDialogButtonBox*>())
    {
        if (QPushButton* okButton = buttonBox->button(QDialogButtonBox::Ok))
        {
            okButton->hide();
        }
        if (QPushButton* cancelButton = buttonBox->button(QDialogButtonBox::Cancel))
        {
            cancelButton->hide();
        }
    }
    QObject::connect(dialog, &QObject::destroyed, []() {
        load_settings();
    });
    *outWidget = dialog;
    return M64ERR_SUCCESS;
}

//
// Input Plugin Functions
//

EXPORT void CALL ControllerCommand(int Control, unsigned char* Command)
{
}

EXPORT void CALL GetKeys(int Control, BUTTONS* Keys)
{
    if (Keys == nullptr || Control < 0 || Control >= NUM_CONTROLLERS)
    {
        return;
    }

    Keys->Value = 0;

    const bool embeddedNetplay = CoreIsEmbeddedNetplayActive();
    if (embeddedNetplay)
    {
        if (l_EmbeddedNetplayLastControl < 0 ||
            Control <= l_EmbeddedNetplayLastControl)
        {
            l_EmbeddedNetplayLocalSubmitted = false;
            l_EmbeddedNetplayFrameAdvanced = false;
        }
        l_EmbeddedNetplayLastControl = Control;

        if (!l_EmbeddedNetplayLocalSubmitted)
        {
            BUTTONS localKeys = {};
            const int localPort = resolve_embedded_netplay_local_gca_port();
            fillLocalKeysFromGCState(localPort, &localKeys);
            CoreSubmitEmbeddedNetplayFrameInput(localKeys.Value);
            l_EmbeddedNetplayLocalSubmitted = true;
            advanceEmbeddedNetplayFrameIfNeeded();
        }

        Keys->Value = l_EmbeddedNetplaySyncedState[Control];
        return;
    }

    fillLocalKeysFromGCState(Control, Keys);
}

EXPORT void CALL InitiateControllers(CONTROL_INFO ControlInfo)
{
    if (l_PollThread.joinable())
    {
        l_PollThreadRunning.store(false);
        l_PollThread.join();
    }

    l_PolledState.store(false);
    l_PollThreadRunning.store(true);
    l_PollThread = std::thread(gca_poll_thread);

    // The adapter may be unplugged at boot. Don't block the match on it;
    // the poll thread keeps trying and input starts once it enumerates.
    for (int i = 0; i < 200 && !l_PolledState.load(); i++)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    const bool embeddedNetplay = CoreIsEmbeddedNetplayActive();

    l_ControllerStateMutex.lock();
    for (int i = 0; i < NUM_CONTROLLERS; i++)
    {
        GameCubeAdapterControllerState state = l_ControllerState[i];
        if (embeddedNetplay)
        {
            ControlInfo.Controls[i].Present = 1;
            ControlInfo.Controls[i].Plugin = PLUGIN_NONE;
            ControlInfo.Controls[i].RawData = 0;
            ControlInfo.Controls[i].Type = CONT_TYPE_STANDARD;
        }
        else
        {
            ControlInfo.Controls[i].Present = gca_controller_connected(state.Status) ? 1 : 0;
        }
    }
    l_ControllerStateMutex.unlock();

    // load settings
    load_settings();
}

EXPORT void CALL ReadController(int Control, unsigned char *Command)
{
}

EXPORT int CALL RomOpen(void)
{
    l_EmbeddedNetplayLocalSubmitted = false;
    l_EmbeddedNetplayFrameAdvanced = false;
    l_EmbeddedNetplayLastControl = -1;
    l_EmbeddedNetplayBoundGcaPort = -1;
    for (int i = 0; i < NUM_CONTROLLERS; i++)
    {
        l_EmbeddedNetplaySyncedState[i] = 0;
    }
    return 1;
}

EXPORT void CALL RomClosed(void)
{
    // wait for polling thread to stop
    if (l_PollThread.joinable())
    {
        l_PollThreadRunning.store(false);
        l_PollThread.join();
    }

    gca_close_device();
}

EXPORT void CALL SDL_KeyDown(int keymod, int keysym)
{
}

EXPORT void CALL SDL_KeyUp(int keymod, int keysym)
{
}
