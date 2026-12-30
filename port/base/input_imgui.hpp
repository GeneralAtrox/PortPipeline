// Live overlays use an empty manual SDL list. Feed the same merged buttons and axes as the
// SDL backend without opening devices on the rendering thread.
#pragma once
#include "input_priv.h"
#include "third_party/imgui/imgui.h"

inline void input_imgui_pad()
{
    auto &io = ImGui::GetIO();
    if (!(io.ConfigFlags & ImGuiConfigFlags_NavEnableGamepad)) return;
    auto p = input_poll_menu_pad();
    if (p.connected) io.BackendFlags |= ImGuiBackendFlags_HasGamepad;
    static constexpr struct { ImGuiKey key; SDL_GamepadButton button; } keys[] = {
        {ImGuiKey_GamepadStart, SDL_GAMEPAD_BUTTON_START}, {ImGuiKey_GamepadBack, SDL_GAMEPAD_BUTTON_BACK},
        {ImGuiKey_GamepadFaceLeft, SDL_GAMEPAD_BUTTON_WEST}, {ImGuiKey_GamepadFaceRight, SDL_GAMEPAD_BUTTON_EAST},
        {ImGuiKey_GamepadFaceUp, SDL_GAMEPAD_BUTTON_NORTH}, {ImGuiKey_GamepadFaceDown, SDL_GAMEPAD_BUTTON_SOUTH},
        {ImGuiKey_GamepadDpadLeft, SDL_GAMEPAD_BUTTON_DPAD_LEFT}, {ImGuiKey_GamepadDpadRight, SDL_GAMEPAD_BUTTON_DPAD_RIGHT},
        {ImGuiKey_GamepadDpadUp, SDL_GAMEPAD_BUTTON_DPAD_UP}, {ImGuiKey_GamepadDpadDown, SDL_GAMEPAD_BUTTON_DPAD_DOWN},
        {ImGuiKey_GamepadL1, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER}, {ImGuiKey_GamepadR1, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER},
        {ImGuiKey_GamepadL3, SDL_GAMEPAD_BUTTON_LEFT_STICK}, {ImGuiKey_GamepadR3, SDL_GAMEPAD_BUTTON_RIGHT_STICK}
    };
    for (auto k : keys) io.AddKeyEvent(k.key, p.button[k.button]);
    auto analog = [&](ImGuiKey key, SDL_GamepadAxis axis, int sign, int dead = 8000) {
        int magnitude = p.axis[axis][sign];
        float value = magnitude <= dead ? 0.f : float(magnitude - dead) / float((sign ? 32767 : 32768) - dead);
        io.AddKeyAnalogEvent(key, value > 0.1f, value);
    };
    analog(ImGuiKey_GamepadL2, SDL_GAMEPAD_AXIS_LEFT_TRIGGER, 1, 0);
    analog(ImGuiKey_GamepadR2, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, 1, 0);
    analog(ImGuiKey_GamepadLStickLeft, SDL_GAMEPAD_AXIS_LEFTX, 0);
    analog(ImGuiKey_GamepadLStickRight, SDL_GAMEPAD_AXIS_LEFTX, 1);
    analog(ImGuiKey_GamepadLStickUp, SDL_GAMEPAD_AXIS_LEFTY, 0);
    analog(ImGuiKey_GamepadLStickDown, SDL_GAMEPAD_AXIS_LEFTY, 1);
    analog(ImGuiKey_GamepadRStickLeft, SDL_GAMEPAD_AXIS_RIGHTX, 0);
    analog(ImGuiKey_GamepadRStickRight, SDL_GAMEPAD_AXIS_RIGHTX, 1);
    analog(ImGuiKey_GamepadRStickUp, SDL_GAMEPAD_AXIS_RIGHTY, 0);
    analog(ImGuiKey_GamepadRStickDown, SDL_GAMEPAD_AXIS_RIGHTY, 1);
}
