// Gamepad devices for isolated SDL diagnostics. The release module does not
// register these controls. Devices exist only in this SDL process.
static std::array<SDL_Joystick*, 2> testPads{};

static bool ValidTestPlayer(int player)
{
    return player >= 1 && player <= static_cast<int>(testPads.size());
}

int AttachTestGamepad(int player)
{
    if (!ValidTestPlayer(player) || testPads[player - 1]) return -1;
    if (!SDL_WasInit(SDL_INIT_GAMECONTROLLER) && SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER) < 0) {
        OsiError("Could not initialize SDL test controller input: " << SDL_GetError());
        return -2;
    }
    auto index = SDL_JoystickAttachVirtual(SDL_JOYSTICK_TYPE_GAMECONTROLLER,
        SDL_CONTROLLER_AXIS_MAX, SDL_CONTROLLER_BUTTON_MAX, 0);
    if (index < 0) {
        OsiError("Could not attach SDL test controller: " << SDL_GetError());
        return -2;
    }
    auto pad = SDL_JoystickOpen(index);
    if (!pad || !SDL_IsGameController(index)) {
        if (pad) SDL_JoystickClose(pad);
        SDL_JoystickDetachVirtual(index);
        return -3;
    }
    testPads[player - 1] = pad;
    SDL_JoystickSetPlayerIndex(pad, player - 1);
    SDL_JoystickSetVirtualAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERLEFT, -32768);
    SDL_JoystickSetVirtualAxis(pad, SDL_CONTROLLER_AXIS_TRIGGERRIGHT, -32768);
    return SDL_JoystickInstanceID(pad);
}

bool SetTestGamepadButton(int player, int button, bool down)
{
    if (!ValidTestPlayer(player) || button < 0 || button >= SDL_CONTROLLER_BUTTON_MAX) return false;
    auto pad = testPads[player - 1];
    return pad && SDL_JoystickSetVirtualButton(pad, button, down ? SDL_PRESSED : SDL_RELEASED) == 0;
}

bool SetTestGamepadAxis(int player, int axis, int value)
{
    if (!ValidTestPlayer(player) || axis < 0 || axis >= SDL_CONTROLLER_AXIS_MAX || value < -32768 || value > 32767) return false;
    auto pad = testPads[player - 1];
    return pad && SDL_JoystickSetVirtualAxis(pad, axis, static_cast<Sint16>(value)) == 0;
}

bool DetachTestGamepad(int player)
{
    if (!ValidTestPlayer(player)) return false;
    auto& pad = testPads[player - 1];
    if (!pad) return true;
    auto id = SDL_JoystickInstanceID(pad);
    SDL_JoystickClose(pad);
    pad = nullptr;
    for (int index = 0; index < SDL_NumJoysticks(); ++index) {
        if (SDL_JoystickGetDeviceInstanceID(index) == id && SDL_JoystickIsVirtual(index)) {
            return SDL_JoystickDetachVirtual(index) == 0;
        }
    }
    return false;
}
