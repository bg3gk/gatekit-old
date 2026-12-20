#include <Extender/ScriptExtender.h>
#include <Extender/Client/IMGUI/Objects.h>
#include <SDL_misc.h>

/// <lua_module>IMGUI</lua_module>
BEGIN_NS(ecl::lua::imgui)

ImguiHandle NewWindow(lua_State* L, char const* name)
{
    auto& ui = ClientState::FromLua(L)->IMGUI();
    auto window = ui.CreateRenderable<extui::Window>();
    window->Label = name;

    if (window->Label.empty()) {
        WARN_ONCE("Creating window with empty label - window will not be drawn until a Label or IDContext is assigned!");
    }

    return window;
}

void EnableDemo(lua_State* L, bool enabled)
{
    WARN("EnableDemo() is deprecated, use ToggleDebugTools() instead");
}

void ToggleDebugTools(lua_State* L, GuiDebugToolFlags flags)
{
    ClientState::FromLua(L)->IMGUI().ToggleDebugTools(flags);
}

// LoadFont(name, path, size[, mergePath, mergeFirst, mergeLast])
// The optional part adds the glyphs with code points mergeFirst..mergeLast of a second font file
// (an icon font, for instance) to the font being loaded.
bool LoadFont(FixedString const& name, char const* path, float size,
    std::optional<STDString> mergePath, std::optional<uint32_t> mergeFirst, std::optional<uint32_t> mergeLast)
{
    if (!gExtender->IMGUI().WasUIInitialized()) {
        ERR("LoadFont() called before IMGUI was initialized!");
        return false;
    }

    OPTICK_EVENT();
    return gExtender->IMGUI().LoadFont(name, path, size,
        mergePath ? mergePath->c_str() : nullptr, mergeFirst ? *mergeFirst : 0, mergeLast ? *mergeLast : 0);
}

// Ext.IMGUI.GetImageSize(name) -> { width, height } in pixels, or nil if there is no such image.
// `name` is what AddImage() takes: an atlas icon, a texture resource GUID, or the path of an image
// file in the game's data ("Public/MyMod/GUI/logo.png").
std::optional<glm::vec2> GetImageSize(FixedString name)
{
    if (!gExtender->IMGUI().WasUIInitialized()) return {};

    extui::ImageReference image;
    if (!image.Bind(name)) return {};
    return image.Size;
}

// Ext.IMGUI.LoadImageFile(path) -> { width, height } in pixels, or nil.
// GateKit, a convenience of the extender and not something the game does: `path` is a path of the
// machine's file system ("E:/pictures/logo.png"), read directly from the disk, where AddImage()
// alone reads only through the game's data. Once loaded the picture is known under that same
// path: AddImage(path), SetBackgroundImage(path) and GetImageSize(path) take it. It stays loaded
// until UnloadImageFile(path).
std::optional<glm::vec2> LoadImageFile(FixedString path)
{
    if (!gExtender->IMGUI().WasUIInitialized()) return {};

    if (!extui::ImageReference::IsFilePath(path)) {
        OsiError("Not an image file path (png, jpg, tga, bmp and BC7 DDS are supported): " << path.GetString());
        return {};
    }

    auto result = gExtender->IMGUI().RegisterFileTexture(path, true);
    if (!result) return {};
    return glm::vec2((float)result->Width, (float)result->Height);
}

// Ext.IMGUI.UnloadImageFile(path): gives up what one LoadImageFile(path) holds; the texture is
// released once nothing shows it any more.
void UnloadImageFile(FixedString path)
{
    gExtender->IMGUI().UnregisterFileTexture(path);
}

// Names of the fonts that can be assigned to an element's Font
Array<FixedString> GetFontNames()
{
    return gExtender->IMGUI().GetFontNames();
}

void SetScale(float scale)
{
    WARN("Ext.IMGUI.SetScale() is deprecated; UI scaling is managed by SE");
}

void SetUIScaleMultiplier(float scale)
{
    gExtender->IMGUI().SetUIScaleMultiplier(scale);
}

void SetFontScaleMultiplier(float scale)
{
    gExtender->IMGUI().SetFontScaleMultiplier(scale);
}

glm::ivec2 GetViewportSize()
{
    return gExtender->IMGUI().GetViewportSize();
}

// What the UI is drawn with and into: { Renderer = "DX11" | "Vulkan", SwapChainFormat = n,
// RenderTargetViewFormat = n, RenderTargetFormat = n } (formats as DXGI_FORMAT / VkFormat numbers;
// the render target entries are DX11 only and 0 until a frame was drawn).
// Colours given to IMGUI are written to that target as they are, so how they end up on screen
// depends on its format and on what the game does with it afterwards.
UserReturn GetBackendInfo(lua_State* L)
{
    auto info = gExtender->IMGUI().GetBackendInfo();
    lua_newtable(L);
    settable(L, "Renderer", info.Renderer);
    settable(L, "SwapChainFormat", info.SwapChainFormat);
    settable(L, "RenderTargetViewFormat", info.RenderTargetViewFormat);
    settable(L, "RenderTargetFormat", info.RenderTargetFormat);
    settable(L, "HDR10", info.HDR10);
    settable(L, "PaperWhiteNits", info.PaperWhiteNits);
    return 1;
}

// How bright sRGB white is drawn when the game outputs HDR10 (default 200 nits)
void SetPaperWhite(float nits)
{
    gExtender->IMGUI().SetPaperWhite(nits);
}

// The clipboard is read and written through Win32 directly instead of ImGui::GetClipboardText():
// Lua does not run on the thread that owns the ImGui context.
std::optional<STDString> GetClipboardText()
{
    if (!IsClipboardFormatAvailable(CF_UNICODETEXT) || !OpenClipboard(NULL)) {
        return {};
    }

    std::optional<STDString> text;
    auto handle = GetClipboardData(CF_UNICODETEXT);
    if (handle != NULL) {
        auto data = (wchar_t const*)GlobalLock(handle);
        if (data != nullptr) {
            text.emplace(ToUTF8(WStringView(data)));
            GlobalUnlock(handle);
        }
    }

    CloseClipboard();
    return text;
}

bool SetClipboardText(StringView text)
{
    auto wide = FromUTF8(text);
    auto bytes = (wide.size() + 1) * sizeof(wchar_t);
    auto handle = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (handle == NULL) {
        return false;
    }

    auto data = (wchar_t*)GlobalLock(handle);
    memcpy(data, wide.c_str(), bytes);
    GlobalUnlock(handle);

    if (!OpenClipboard(NULL)) {
        GlobalFree(handle);
        return false;
    }

    EmptyClipboard();
    // On success the clipboard owns the memory
    bool ok = SetClipboardData(CF_UNICODETEXT, handle) != NULL;
    if (!ok) {
        GlobalFree(handle);
    }

    CloseClipboard();
    return ok;
}

bool OpenWebLink(char const* url)
{
    std::string_view address(url);
    if (!(address.starts_with("https://") || address.starts_with("http://"))
        || address.size() > 4096 || address.find_first_of(" \t\r\n") != std::string_view::npos) return false;
    return SDL_OpenURL(url) == 0;
}

std::tuple<int, int, STDString> DecodeArtworkThumbnail(StringView bytes, int limit)
{
    return gExtender->IMGUI().DecodeArtworkThumbnail(bytes, limit);
}

void RegisterIMGUILib()
{
    DECLARE_MODULE(IMGUI, Client)
    BEGIN_MODULE()
    MODULE_FUNCTION(NewWindow)
    MODULE_FUNCTION(EnableDemo)
    MODULE_FUNCTION(ToggleDebugTools)
    MODULE_FUNCTION(LoadFont)
    MODULE_FUNCTION(GetFontNames)
    MODULE_FUNCTION(GetImageSize)
    MODULE_FUNCTION(LoadImageFile)
    MODULE_FUNCTION(UnloadImageFile)
    MODULE_FUNCTION(SetScale)
    MODULE_FUNCTION(SetUIScaleMultiplier)
    MODULE_FUNCTION(SetFontScaleMultiplier)
    MODULE_FUNCTION(GetViewportSize)
    MODULE_FUNCTION(GetBackendInfo)
    MODULE_FUNCTION(SetPaperWhite)
    MODULE_FUNCTION(GetClipboardText)
    MODULE_FUNCTION(SetClipboardText)
    MODULE_FUNCTION(OpenWebLink)
    MODULE_FUNCTION(DecodeArtworkThumbnail)
    END_MODULE()
}

END_NS()
