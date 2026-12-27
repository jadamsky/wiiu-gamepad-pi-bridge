// SPDX-License-Identifier: GPL-3.0-only
// Does Windows show games an Xbox controller? Plugs a virtual one in for a moment, presses A and reads it back.
#include <windows.h>
#include <ViGEm/Client.h>
#include <Xinput.h>
#include <cstdio>
int main()
{
    const auto client = vigem_alloc();
    if (const auto e = vigem_connect(client); !VIGEM_SUCCESS(e))
        return std::printf("no driver: error %08x\n", unsigned(e)), 1;
    const auto pad = vigem_target_x360_alloc();
    if (const auto e = vigem_target_add(client, pad); !VIGEM_SUCCESS(e))
        return std::printf("cannot plug a controller in: error %08x\n", unsigned(e)), 1;
    ULONG player = 99;
    for (int i = 0; i < 30 && !VIGEM_SUCCESS(vigem_target_x360_get_user_index(client, pad, &player)); ++i)
        Sleep(100);
    XUSB_REPORT report{};
    report.wButtons = XUSB_GAMEPAD_A;
    report.sThumbLX = 12345;
    vigem_target_x360_update(client, pad, report);
    XINPUT_STATE seen{};
    DWORD result = ERROR_DEVICE_NOT_CONNECTED;
    for (int i = 0; i < 20 && !(result == ERROR_SUCCESS && seen.Gamepad.wButtons); ++i)
        Sleep(50), result = XInputGetState(player, &seen);
    std::printf("player %lu, read back: error %lu, buttons %04x, left stick %d\n", player + 1, result, seen.Gamepad.wButtons, seen.Gamepad.sThumbLX);
    vigem_target_remove(client, pad);
    vigem_target_free(pad);
    vigem_disconnect(client);
    vigem_free(client);
    return result != ERROR_SUCCESS || seen.Gamepad.wButtons != XUSB_GAMEPAD_A;
}
