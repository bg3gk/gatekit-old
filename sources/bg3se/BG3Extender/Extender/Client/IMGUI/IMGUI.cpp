#include <stdafx.h>
// Decoder for the image files mods bring (see IMGUIManager::RegisterFileTexture)
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_STDIO
#define STBI_ONLY_PNG
#define STBI_ONLY_JPEG
#define STBI_ONLY_TGA
#define STBI_ONLY_BMP
// Encoder for the screenshots the rendering backend takes (see ScreenshotWriter)
#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#pragma warning(push, 0)
#include <External/stb/stb_image.h>
#include <External/stb/stb_image_write.h>
#define BCDEC_STATIC
#define BCDEC_IMPLEMENTATION
#include <External/bcdec/bcdec.h>
#pragma warning(pop)

#include <Extender/Client/IMGUI/IMGUI.h>
#include <Extender/Client/IMGUI/Objects.h>
#include <Extender/Client/ExtensionStateClient.h>
#include <Extender/Shared/ScriptHelpers.h>
#include <Extender/Version.h>
#include <CoreLib/Wrappers.h>
#include <fstream>

// #define IMGUI_DEBUG(msg, ...) DEBUG("[IMGUI] " msg, __VA_ARGS__)
#define IMGUI_DEBUG(msg, ...)

#define IMGUI_FRAME_DEBUG(msg, ...) if ((frameNo_ % 100) == 0) { IMGUI_DEBUG(msg, __VA_ARGS__); }

#include <Extender/Client/IMGUI/Vulkan.inl>
#include <Extender/Client/IMGUI/DX11.inl>
#include <Lua/Shared/LuaMethodCallHelpers.h>

BEGIN_NS(extui)

void DrawingContext::PushScaling(GuiMeasureScaling scaling)
{
    ScalingStack.push_back(Scaling);
    Scaling = scaling;
}

void DrawingContext::PopScaling()
{
    Scaling = ScalingStack.pop_last();
}

ImageReference::~ImageReference()
{
    if (TextureHandle) {
        if (isFile_) {
            gExtender->IMGUI().UnregisterFileTexture(TextureResource);
        } else {
            gExtender->IMGUI().UnregisterTexture(TextureHandle, TextureResource);
        }
    }
}

// A name with a directory separator and an image extension is a file; icon names and texture GUIDs have neither
bool ImageReference::IsFilePath(FixedString const& name)
{
    auto path = name.GetStringView();
    if (path.find('/') == StringView::npos && path.find('\\') == StringView::npos) return false;

    auto dot = path.rfind('.');
    if (dot == StringView::npos) return false;

    STDString ext(path.substr(dot + 1));
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return (char)std::tolower(c); });
    return ext == "png" || ext == "jpg" || ext == "jpeg" || ext == "tga" || ext == "bmp" || ext == "dds";
}

bool ImageReference::BindFile(FixedString const& path)
{
    auto result = gExtender->IMGUI().RegisterFileTexture(path);
    if (!result) return false;

    TextureResource = path;
    TextureHandle = result->OpaqueHandle;
    Size = glm::vec2((float)result->Width, (float)result->Height);
    isFile_ = true;
    return true;
}

bool ImageReference::Bind(FixedString const& iconOrTexture)
{
    if (IsFilePath(iconOrTexture)) {
        if (!BindFile(iconOrTexture)) {
            WARN("Unable to load image file '%s'", iconOrTexture.GetString());
            return false;
        }

        return true;
    }

    if (!BindIcon(iconOrTexture) && !BindTexture(iconOrTexture)) {
        WARN("Unable to load icon or texture resource '%s'", iconOrTexture.GetString());
        return false;
    }

    return true;
}

bool ImageReference::BindTexture(FixedString const& textureUuid)
{
    TextureResource = textureUuid;
    auto result = gExtender->IMGUI().RegisterTexture(textureUuid);
    if (result) {
        TextureHandle = result->OpaqueHandle;
        Size = glm::vec2((float)result->Width, (float)result->Height);
        return true;
    } else {
        return false;
    }
}

bool ImageReference::BindIcon(FixedString const& iconName)
{
    auto atlas = (*GetStaticSymbols().ls__gTextureAtlasMap)->IconMap.get_or_default(iconName);
    if (!atlas) {
        return false;
    }

    auto uvs = atlas->Icons.get_or_default(iconName);
    if (!uvs) {
        WARN("Failed to find UVs for icon '%s'", iconName.GetString());
        return false;
    }

    auto texture = gExtender->IMGUI().RegisterTexture(atlas->TextureUuid);
    if (!texture) {
        WARN("Failed to load texture '%s' for icon '%s'", atlas->TextureUuid.GetString(), iconName.GetString());
        return false;
    }

    Size = glm::vec2(
        static_cast<float>(atlas->IconWidth),
        static_cast<float>(atlas->IconHeight)
    );

    UV0 = uvs->UV0;
    UV1 = uvs->UV1;

    TextureResource = atlas->TextureUuid;
    Icon = iconName;
    TextureHandle = texture->OpaqueHandle;
    return true;
}

ImTextureID ImageReference::PrepareRender()
{
    if (TextureId) return TextureId;
    if (!IsValid()) return ImTextureID();

    auto tex = gExtender->IMGUI().BindTexture(TextureHandle);
    if (tex) {
        TextureId = *tex;
    } else {
        // Failed to create render texture, remove binding
        if (isFile_) {
            gExtender->IMGUI().UnregisterFileTexture(TextureResource);
        } else {
            gExtender->IMGUI().UnregisterTexture(TextureHandle, TextureResource);
        }
        TextureHandle = 0;
    }

    return TextureId;
}

template <class T>
T* TreeParent::AddChild()
{
    auto child = Manager->CreateRenderable<T>();
    child->Parent = Handle;
    Children.push_back(child->Handle);
    return child;
}

RenderingBackend::~RenderingBackend() {}

Renderable::~Renderable() {}

void Renderable::Destroy()
{
    if (Parent != InvalidHandle) {
        auto parent = Manager->GetRenderable(Parent);
        if (parent != nullptr) {
            static_cast<TreeParent*>(parent)->RemoveChild(lua::ImguiHandle(Handle));
        }
    } else {
        Manager->DestroyRenderable(Handle);
    }
}

lua::ImguiHandle Renderable::GetParent() const
{
    return lua::ImguiHandle(Parent);
}

bool StyledRenderable::OverridesClickEvent() const
{
    return false;
}

lua::ImguiHandle StyledRenderable::GetDragPreview() const
{
    return lua::ImguiHandle(DragPreview);
}

FixedString StyledRenderable::GetDragDropType() const
{
    return DragDropType;
}

void StyledRenderable::SetDragDropType(lua_State* L, FixedString type)
{
    if (type.GetLength() >= IM_ARRAYSIZE(ImGuiPayload::DataType)) {
        luaL_error(L, "Drag drop type must be at most %d characters", IM_ARRAYSIZE(ImGuiPayload::DataType));
        return;
    }

    DragDropType = type;
}

void StyledRenderable::Render(DrawingContext& context)
{
    if (!Visible) return;

    ImFont* font{ nullptr };
    PushStyleChanges(context);
    PushWindowStyleChanges(context, font);

    bool isWindow = GetType() == IMGUIObjectType::Window;
    // Kept alive locally: the decoration may be cleared while the element is drawn
    auto decoration = (decoration_ && decoration_->Any() && CanDecorateItem()) ? decoration_ : nullptr;
    ImDrawList* drawList{ nullptr };

    if (!isWindow) {
        auto avail = ImGui::GetContentRegionAvail();
        LastAvail = glm::vec2(avail.x, avail.y);
    }

    if (decoration) {
        // The element is drawn into the upper of two layers; once its rectangle is known,
        // the decoration goes into the lower one
        drawList = ImGui::GetWindowDrawList();
        decoration->Splitter.Split(drawList, 2);
        decoration->Splitter.SetCurrentChannel(drawList, 1);
    }

    StyledRender(context);
    UpdateStatusFlags();
    FireEvents();

    if (!isWindow) {
        auto min = ImGui::GetItemRectMin();
        auto max = ImGui::GetItemRectMax();
        LastRect = glm::vec4(min.x, min.y, max.x, max.y);
    }

    if (decoration) {
        decoration->Splitter.SetCurrentChannel(drawList, 0);
        auto pad = context.Scale(decoration->Padding);
        decoration->Draw(drawList,
            ImVec2(LastRect.x - pad.x, LastRect.y - pad.y), ImVec2(LastRect.z + pad.x, LastRect.w + pad.y),
            context.Scale(1.0f), true);
        decoration->Splitter.Merge(drawList);
    }

    PopWindowStyleChanges(font);
    PopStyleChanges();

    DrawTooltip(context);
    HandleDragDrop(context);
}


void StyledRenderable::FireEvents()
{
    if (OnClick && !OverridesClickEvent() && ImGui::IsItemClicked(ImGuiMouseButton_Left)) {
        Manager->GetEventQueue().Call(OnClick, lua::ImguiHandle(Handle));
    }
    
    if (OnRightClick && ImGui::IsItemClicked(ImGuiMouseButton_Right)) {
        Manager->GetEventQueue().Call(OnRightClick, lua::ImguiHandle(Handle));
    }

    if (OnActivate && ImGui::IsItemActivated()) {
        Manager->GetEventQueue().Call(OnActivate, lua::ImguiHandle(Handle));
    }

    if (OnDeactivate && ImGui::IsItemDeactivated()) {
        Manager->GetEventQueue().Call(OnDeactivate, lua::ImguiHandle(Handle));
    }

    // IsItemHovered() is expensive so we need to make sure we have a handler before doing a hover check
    if (OnHoverEnter || OnHoverLeave) {
        auto hovered = ImGui::IsItemHovered();
        if (WasHovered != hovered) {
            if (hovered && OnHoverEnter) {
                Manager->GetEventQueue().Call(OnHoverEnter, lua::ImguiHandle(Handle));
            }
            if (!hovered && OnHoverLeave) {
                Manager->GetEventQueue().Call(OnHoverLeave, lua::ImguiHandle(Handle));
            }
        }
        WasHovered = hovered;
    }
}


void StyledRenderable::HandleDragDrop(DrawingContext& context)
{
    if (CanDrag && DragDropType) {
        if (ImGui::BeginDragDropSource((ImGuiDragDropFlags)DragFlags)) {
            if (!IsDragging) {
                if (OnDragStart) {
                    DragPreview = Manager->CreateRenderable<Group>()->Handle;
                    Manager->GetEventQueue().Call(OnDragStart, lua::ImguiHandle(Handle), lua::ImguiHandle(DragPreview));
                }
                IsDragging = true;
            }

            ImGui::SetDragDropPayload(DragDropType.GetString(), &Handle, sizeof(Handle));
            if (DragPreview) {
                auto preview = Manager->GetRenderable(DragPreview);
                if (preview) {
                    preview->Render(context);
                }
            }
            ImGui::EndDragDropSource();
        } else if (IsDragging) {
            Manager->GetEventQueue().Call(OnDragEnd, lua::ImguiHandle(Handle));
            if (DragPreview) {
                Manager->DestroyRenderable(DragPreview);
                DragPreview = InvalidHandle;
            }
            IsDragging = false;
        }
    }

    if (DragDropType && OnDragDrop && ImGui::BeginDragDropTarget())
    {
        auto payload = ImGui::AcceptDragDropPayload(DragDropType.GetString(), (ImGuiDragDropFlags)DropFlags);
        if (payload) {
            auto source = *static_cast<HandleType*>(payload->Data);
            Manager->GetEventQueue().Call(OnDragDrop, lua::ImguiHandle(Handle), lua::ImguiHandle(source));
        }
        ImGui::EndDragDropTarget();
    }
}


void StyledRenderable::DrawTooltip(DrawingContext& context)
{
    if (tooltip_) {
        auto tooltip = Manager->GetRenderable(tooltip_.Handle);
        if (tooltip) tooltip->Render(context);
    }
}


void StyledRenderable::UpdateStatusFlags()
{
    auto status = (GuiItemStatusFlags)ImGui::GetItemStatusFlags();
    if (ImGui::IsItemFocused()) status |= GuiItemStatusFlags::Focused;
    if (ImGui::IsItemActive()) status |= GuiItemStatusFlags::Active;
    if (StatusFlags != status) StatusFlags = status;
}


void StyledRenderable::AnimateStyle(GuiStyleVar var, float from, float to, float seconds)
{
    for (uint32_t i = 0; i < animations_.size(); i++) {
        if (!animations_[i].IsColor && animations_[i].Var == var) {
            animations_.ordered_remove_at(i);
            break;
        }
    }

    SetStyleVar(var, from, {});
    animations_.push_back(StyleAnimation{ .IsColor = false, .Var = var,
        .From = glm::vec4(from), .To = glm::vec4(to), .Duration = seconds });
}


void StyledRenderable::AnimateColor(GuiColor color, glm::vec4 from, glm::vec4 to, float seconds)
{
    for (uint32_t i = 0; i < animations_.size(); i++) {
        if (animations_[i].IsColor && animations_[i].Color == color) {
            animations_.ordered_remove_at(i);
            break;
        }
    }

    SetStyleColor(color, from);
    animations_.push_back(StyleAnimation{ .IsColor = true, .Color = color, .From = from, .To = to, .Duration = seconds });
}


bool StyledRenderable::IsAnimating() const
{
    return !animations_.empty();
}


// Writes the current value of each running animation into the element's style, so the rest of
// the rendering (and GetStyle / GetColor) sees an ordinary style value. The clock starts on the
// first frame the element is drawn after the animation was requested.
void StyledRenderable::UpdateAnimations()
{
    auto now = ImGui::GetTime();
    for (uint32_t i = 0; i < animations_.size(); ) {
        auto& anim = animations_[i];
        if (anim.StartTime < 0.0) anim.StartTime = now;

        auto t = anim.Duration > 0.0f ? (float)((now - anim.StartTime) / anim.Duration) : 1.0f;
        bool done = t >= 1.0f;
        t = std::clamp(t, 0.0f, 1.0f);
        // Smoothstep: eases in and out
        t = t * t * (3.0f - 2.0f * t);
        auto value = anim.From + (anim.To - anim.From) * t;

        if (anim.IsColor) {
            SetStyleColor(anim.Color, value);
        } else {
            SetStyleVar(anim.Var, value.x, {});
        }

        if (done) {
            animations_.ordered_remove_at(i);
        } else {
            i++;
        }
    }
}


void StyledRenderable::PushStyleChanges(DrawingContext& context)
{
    if (!animations_.empty()) UpdateAnimations();

    for (auto const& var : StyleVars) {
        auto varInfo = ImGui::GetStyleVarInfo((ImGuiStyleVar)var.Key);
        if (varInfo->Count == 2) {
            ImGui::PushStyleVar((ImGuiStyleVar)var.Key, ToImVec(var.Value));
        } else {
            ImGui::PushStyleVar((ImGuiStyleVar)var.Key, var.Value.x);
        }
    }

    for (auto const& var : StyleColors) {
        ImGui::PushStyleColor((ImGuiCol)var.Key, ToImVec(var.Value));
    }

    if (ItemFlags != (GuiItemFlags)0) {
        if ((ItemFlags & GuiItemFlags::Disabled) != (GuiItemFlags)0) {
            ImGui::BeginDisabled();
        }

        ImGui::PushItemFlag((ImGuiItemFlags)ItemFlags, true);
    }

    if (ItemWidth) ImGui::SetNextItemWidth(context.Scale(*ItemWidth));
}


void StyledRenderable::PopStyleChanges()
{
    if (ItemFlags != (GuiItemFlags)0) {
        ImGui::PopItemFlag();
        if ((ItemFlags & GuiItemFlags::Disabled) != (GuiItemFlags)0) {
            ImGui::EndDisabled();
        }
    }

    if (!StyleColors.empty()) {
        ImGui::PopStyleColor(StyleColors.size());
    }

    if (!StyleVars.empty()) {
        ImGui::PopStyleVar(StyleVars.size());
    }
}


void StyledRenderable::PushWindowStyleChanges(DrawingContext& context, ImFont*& font)
{
    float fontSize{ 0.0f };
    if (Font) {
        auto info = gExtender->IMGUI().GetFont(Font);
        if (info) {
            font = info->Font;
            fontSize = info->SizePixels;
        }
    }

    if (FontSize && *FontSize > 0.0f) {
        // A size of its own for this element and its children, in the units LoadFont() sizes use.
        // Without a Font the font in effect is kept and only resized.
        if (!font) font = ImGui::GetFont();
        fontSize = *FontSize;
    }

    if (font && font->IsLoaded()) ImGui::PushFont(font, fontSize);

    if (!IDContext.empty()) {
        ImGui::PushID(IDContext.data(), IDContext.data() + IDContext.size());
    } else if (Label.empty()) {
        ImGui::PushID((int32_t)Handle | (int32_t)(Handle >> 32));
    }

    if (PositionOffset) {
        auto pos = ImGui::GetCursorPos();
        auto offset = context.Scale(*PositionOffset);
        ImGui::SetCursorPos(ImVec2(pos.x + offset.x, pos.y + offset.y));
    } else if (AbsolutePosition) {
        ImGui::SetCursorPos(ToImVec(*AbsolutePosition));
    }

    if (RequestActivate) {
        ImGui::ActivateItemByID(ImGui::GetCurrentWindow()->GetID(Label.c_str()));
        RequestActivate = false;
    }

    if (SameLine) ImGui::SameLine();
    if (SamePosition) ImGui::SamePosition();
    if (TextWrapPos) ImGui::PushTextWrapPos(context.Scale(*TextWrapPos));
}


void StyledRenderable::PopWindowStyleChanges(ImFont* font)
{
    if (TextWrapPos) ImGui::PopTextWrapPos();

    if (!IDContext.empty() || Label.empty()) {
        ImGui::PopID();
    }

    if (font && font->IsLoaded()) ImGui::PopFont();
}


std::optional<float> StyledRenderable::GetStyleVar(GuiStyleVar var)
{
    for (auto& kv : StyleVars) {
        if (kv.Key == var) {
            return kv.Value.x;
        }
    }

    return {};
}


void StyledRenderable::SetStyleVar(GuiStyleVar var, float value, std::optional<float> value2)
{
    for (auto& kv : StyleVars) {
        if (kv.Key == var) {
            kv.Value = glm::vec2(value, value2 ? *value2 : value);
            return;
        }
    }

    StyleVars.push_back(StyleVar{ var, glm::vec2(value, value2 ? *value2 : value) });
}


std::optional<glm::vec4> StyledRenderable::GetStyleColor(GuiColor color)
{
    for (auto& kv : StyleColors) {
        if (kv.Key == color) {
            return kv.Value;
        }
    }

    return {};
}


void StyledRenderable::SetStyleColor(GuiColor color, glm::vec4 value)
{
    for (auto& kv : StyleColors) {
        if (kv.Key == color) {
            kv.Value = value;
            return;
        }
    }

    StyleColors.push_back(StyleColor{ color, value });
}


void StyledRenderable::ClearStyleVar(GuiStyleVar var)
{
    for (uint32_t i = 0; i < StyleVars.size(); i++) {
        if (StyleVars[i].Key == var) {
            StyleVars.ordered_remove_at(i);
            return;
        }
    }
}


void StyledRenderable::ClearStyleColor(GuiColor color)
{
    for (uint32_t i = 0; i < StyleColors.size(); i++) {
        if (StyleColors[i].Key == color) {
            StyleColors.ordered_remove_at(i);
            return;
        }
    }
}


Decoration& StyledRenderable::GetDecoration()
{
    if (!decoration_) {
        decoration_ = std::make_shared<Decoration>();
    }

    return *decoration_;
}


// Elements that are not a single item of their parent window, or that switch draw channels
// themselves (tables), cannot be wrapped in the two-layer split used for decorations
bool StyledRenderable::CanDecorateItem()
{
    switch (GetType()) {
    case IMGUIObjectType::Window:
    case IMGUIObjectType::Table:
    case IMGUIObjectType::TableRow:
    case IMGUIObjectType::TableCell:
    case IMGUIObjectType::Tooltip:
    case IMGUIObjectType::Popup:
    case IMGUIObjectType::MenuBar:
    case IMGUIObjectType::Menu:
    case IMGUIObjectType::MenuItem:
        return false;

    default:
        return true;
    }
}


void StyledRenderable::SetBackground(std::optional<glm::vec4> color)
{
    GetDecoration().Fill = color;
}


void StyledRenderable::SetBackgroundGradient(std::optional<glm::vec4> from, std::optional<glm::vec4> to, std::optional<float> angle)
{
    auto& decoration = GetDecoration();
    decoration.GradientFrom = from;
    decoration.GradientTo = to;
    decoration.GradientAngle = angle ? *angle : 180.0f;
}


void StyledRenderable::SetBackgroundRounding(float rounding)
{
    GetDecoration().Rounding = rounding;
}


void StyledRenderable::SetBackgroundPadding(float x, std::optional<float> y)
{
    GetDecoration().Padding = glm::vec2(x, y ? *y : x);
}


void StyledRenderable::SetBorder(std::optional<glm::vec4> color, std::optional<float> size)
{
    auto& decoration = GetDecoration();
    decoration.BorderColor = color;
    decoration.BorderSize = size ? *size : 1.0f;
}


void StyledRenderable::SetShadow(std::optional<glm::vec4> color, std::optional<float> size, std::optional<float> offsetX, std::optional<float> offsetY)
{
    auto& decoration = GetDecoration();
    decoration.ShadowColor = color;
    decoration.ShadowSize = size ? *size : 8.0f;
    decoration.ShadowOffset = glm::vec2(offsetX ? *offsetX : 0.0f, offsetY ? *offsetY : 0.0f);
}


void StyledRenderable::SetBackgroundImage(std::optional<FixedString> iconOrTexture, std::optional<FixedString> mode,
    std::optional<glm::vec4> tint, std::optional<float> border)
{
    auto& decoration = GetDecoration();
    decoration.Image.reset();
    if (!iconOrTexture || !*iconOrTexture) return;

    auto image = std::make_shared<ImageReference>();
    if (!image->Bind(*iconOrTexture)) return;

    decoration.Image = image;
    decoration.ImageTint = tint ? *tint : glm::vec4(1.0f);
    decoration.ImageBorder = border ? *border : 0.0f;
    decoration.ImageDrawMode = ImageMode::Stretch;
    if (mode) {
        auto name = mode->GetStringView();
        if (name == "Tile") decoration.ImageDrawMode = ImageMode::Tile;
        else if (name == "Slice") decoration.ImageDrawMode = ImageMode::Slice;
    }
}


void StyledRenderable::ClearDecoration()
{
    decoration_.reset();
}


// Draws an image into a rectangle in one of the ImageMode ways. `scale` converts the image's own
// pixels to screen pixels for the Tile and Slice modes.
static void DrawImageInRect(ImDrawList* drawList, ImageReference& image, ImageMode mode, ImVec2 min, ImVec2 max,
    glm::vec4 const& tintColor, float border, float rounding, float scale)
{
    auto texture = image.PrepareRender();
    if (!texture || image.Size.x <= 0.0f || image.Size.y <= 0.0f) return;

    auto tint = ImGui::ColorConvertFloat4ToU32(ToImVec(tintColor));
    auto uv0 = ToImVec(image.UV0);
    auto uv1 = ToImVec(image.UV1);

    if (mode == ImageMode::Tile) {
        auto tile = ImVec2(image.Size.x * scale, image.Size.y * scale);
        // A sanity limit: a tiny texture over a large area would otherwise emit a huge mesh
        if (tile.x < 1.0f || tile.y < 1.0f || ((max.x - min.x) / tile.x) * ((max.y - min.y) / tile.y) > 4096.0f) return;

        drawList->PushClipRect(min, max, true);
        for (auto y = min.y; y < max.y; y += tile.y) {
            for (auto x = min.x; x < max.x; x += tile.x) {
                drawList->AddImage(texture, ImVec2(x, y), ImVec2(x + tile.x, y + tile.y), uv0, uv1, tint);
            }
        }
        drawList->PopClipRect();
    } else if (mode == ImageMode::Slice && border > 0.0f) {
        // Screen and texture coordinates of the four cuts along each axis
        auto bx = std::min(border * scale, (max.x - min.x) * 0.5f);
        auto by = std::min(border * scale, (max.y - min.y) * 0.5f);
        auto ux = (uv1.x - uv0.x) * std::min(border / image.Size.x, 0.5f);
        auto uy = (uv1.y - uv0.y) * std::min(border / image.Size.y, 0.5f);
        float xs[4] = { min.x, min.x + bx, max.x - bx, max.x };
        float ys[4] = { min.y, min.y + by, max.y - by, max.y };
        float us[4] = { uv0.x, uv0.x + ux, uv1.x - ux, uv1.x };
        float vs[4] = { uv0.y, uv0.y + uy, uv1.y - uy, uv1.y };
        for (int row = 0; row < 3; row++) {
            for (int col = 0; col < 3; col++) {
                if (xs[col + 1] <= xs[col] || ys[row + 1] <= ys[row]) continue;
                drawList->AddImage(texture, ImVec2(xs[col], ys[row]), ImVec2(xs[col + 1], ys[row + 1]),
                    ImVec2(us[col], vs[row]), ImVec2(us[col + 1], vs[row + 1]), tint);
            }
        }
    } else {
        drawList->AddImageRounded(texture, min, max, uv0, uv1, tint, rounding);
    }
}


// Fills a rounded rectangle with a linear gradient: the rectangle is emitted in one colour and
// its vertices are recoloured by their position along the gradient axis. The alpha ImGui gave
// each vertex (the anti-aliasing fringe) is kept as a factor.
static void AddRectFilledGradient(ImDrawList* drawList, ImVec2 min, ImVec2 max, glm::vec4 const& from, glm::vec4 const& to,
    float angleDegrees, float rounding)
{
    if (max.x <= min.x || max.y <= min.y) return;

    auto radians = angleDegrees * 3.14159265f / 180.0f;
    ImVec2 dir(sinf(radians), -cosf(radians));
    ImVec2 center((min.x + max.x) * 0.5f, (min.y + max.y) * 0.5f);
    auto halfLength = fabsf((max.x - min.x) * 0.5f * dir.x) + fabsf((max.y - min.y) * 0.5f * dir.y);
    if (halfLength <= 0.0f) return;

    int vtxStart = drawList->VtxBuffer.Size;
    drawList->AddRectFilled(min, max, IM_COL32_WHITE, rounding);
    int vtxEnd = drawList->VtxBuffer.Size;

    for (int i = vtxStart; i < vtxEnd; i++) {
        auto& vtx = drawList->VtxBuffer.Data[i];
        auto t = ((vtx.pos.x - center.x) * dir.x + (vtx.pos.y - center.y) * dir.y) / (2.0f * halfLength) + 0.5f;
        t = std::clamp(t, 0.0f, 1.0f);
        auto color = from + (to - from) * t;
        color.a *= (float)((vtx.col >> IM_COL32_A_SHIFT) & 0xFF) / 255.0f;
        vtx.col = ImGui::ColorConvertFloat4ToU32(ToImVec(color));
    }
}


void Decoration::Draw(ImDrawList* drawList, ImVec2 min, ImVec2 max, float scale, bool shadow) const
{
    if (max.x <= min.x || max.y <= min.y) return;

    auto rounding = Rounding * scale;

    if (shadow && ShadowColor && ShadowSize > 0.0f) {
        // A soft edge from a stack of translucent rectangles that grow outwards
        auto size = ShadowSize * scale;
        auto layers = std::clamp((int)ceilf(size / 2.0f), 1, 12);
        auto color = *ShadowColor;
        color.a /= (float)layers;
        auto col = ImGui::ColorConvertFloat4ToU32(ToImVec(color));
        ImVec2 offset(ShadowOffset.x * scale, ShadowOffset.y * scale);
        for (int i = layers; i >= 1; i--) {
            auto grow = size * (float)i / (float)layers;
            drawList->AddRectFilled(
                ImVec2(min.x + offset.x - grow, min.y + offset.y - grow),
                ImVec2(max.x + offset.x + grow, max.y + offset.y + grow),
                col, rounding + grow);
        }
    }

    if (Fill) {
        drawList->AddRectFilled(min, max, ImGui::ColorConvertFloat4ToU32(ToImVec(*Fill)), rounding);
    }

    if (GradientFrom && GradientTo) {
        AddRectFilledGradient(drawList, min, max, *GradientFrom, *GradientTo, GradientAngle, rounding);
    }

    if (Image && Image->IsValid()) {
        DrawImageInRect(drawList, *Image, ImageDrawMode, min, max, ImageTint, ImageBorder, rounding, scale);
    }

    if (BorderColor && BorderSize > 0.0f) {
        drawList->AddRect(min, max, ImGui::ColorConvertFloat4ToU32(ToImVec(*BorderColor)), rounding, BorderSize * scale);
    }
}


lua::ImguiHandle StyledRenderable::Tooltip()
{
    if (tooltip_) return tooltip_;

    tooltip_ = Manager->CreateRenderable<extui::Tooltip>();
    return tooltip_;
}

void StyledRenderable::Activate()
{
    RequestActivate = true;
}

TreeParent::~TreeParent()
{
    RemoveAllChildren();
}


void TreeParent::StyledRender(DrawingContext& context)
{
    if (BeginRender(context)) {
        for (auto childHandle : Children) {
            auto child = Manager->GetRenderable(childHandle);
            if (child) {
                child->Render(context);
            }
        }
    }

    EndRender(context);
}


lua::ImguiHandle TreeParent::AddGroup(char const* label)
{
    auto btn = AddChild<Group>();
    btn->Label = label;
    return btn;
}


lua::ImguiHandle TreeParent::AddCollapsingHeader(char const* label)
{
    auto btn = AddChild<CollapsingHeader>();
    btn->Label = label;
    return btn;
}


lua::ImguiHandle TreeParent::AddTabBar(char const* label)
{
    auto btn = AddChild<TabBar>();
    btn->Label = label;
    return btn;
}


lua::ImguiHandle TreeParent::AddTree(char const* label)
{
    auto e = AddChild<Tree>();
    e->Label = label;
    return e;
}


lua::ImguiHandle TreeParent::AddTable(char const* label, uint32_t columns)
{
    auto tbl = AddChild<Table>();
    tbl->Label = label;
    tbl->Columns = columns;
    return tbl;
}


lua::ImguiHandle TreeParent::AddPopup(char const* label)
{
    auto e = AddChild<Popup>();
    e->Label = label;
    return e;
}


lua::ImguiHandle TreeParent::AddChildWindow(char const* label)
{
    auto e = AddChild<ChildWindow>();
    e->Label = label;
    return e;
}


lua::ImguiHandle TreeParent::AddMenu(char const* label)
{
    auto menu = AddChild<Menu>();
    menu->Label = label;
    return menu;
}


lua::ImguiHandle TreeParent::AddSelectable(char const* label, std::optional<GuiSelectableFlags> flags, std::optional<glm::vec2> size)
{
    auto sel = AddChild<Selectable>();
    sel->Label = label;
    if (flags) sel->Flags = *flags;
    if (size) sel->Size = size;
    return sel;
}


lua::ImguiHandle TreeParent::AddButton(char const* label)
{
    auto btn = AddChild<Button>();
    btn->Label = label;
    return btn;
}


lua::ImguiHandle TreeParent::AddImageButton(char const* label, FixedString iconOrTexture,
    std::optional<glm::vec2> size, std::optional<glm::vec2> uv0, std::optional<glm::vec2> uv1)
{
    auto btn = AddChild<ImageButton>();
    btn->Image.Bind(iconOrTexture);
    if (size) btn->Image.Size = *size;
    if (uv0) btn->Image.UV0 = *uv0;
    if (uv1) btn->Image.UV1 = *uv1;
    btn->Label = label;
    return btn;
}


lua::ImguiHandle TreeParent::AddImage(FixedString iconOrTexture,
    std::optional<glm::vec2> size, std::optional<glm::vec2> uv0, std::optional<glm::vec2> uv1)
{
    auto img = AddChild<Image>();
    img->ImageData.Bind(iconOrTexture);
    if (size) img->ImageData.Size = *size;
    if (uv0) img->ImageData.UV0 = *uv0;
    if (uv1) img->ImageData.UV1 = *uv1;

    return img;
}


lua::ImguiHandle TreeParent::AddIcon(FixedString iconName, std::optional<glm::vec2> size)
{
    WARN("TreeParent::AddIcon() is deprecated; use TreeParent::AddImage() instead");
    return AddImage(iconName, size, {}, {});
}


lua::ImguiHandle TreeParent::AddText(char const* label)
{
    auto txt = AddChild<Text>();
    txt->Label = label;
    return txt;
}


lua::ImguiHandle TreeParent::AddTextLink(char const* label)
{
    auto txt = AddChild<TextLink>();
    txt->Label = label;
    return txt;
}


lua::ImguiHandle TreeParent::AddBulletText(char const* label)
{
    auto txt = AddChild<BulletText>();
    txt->Label = label;
    return txt;
}


lua::ImguiHandle TreeParent::AddSeparatorText(char const* label)
{
    auto txt = AddChild<SeparatorText>();
    txt->Label = label;
    return txt;
}


lua::ImguiHandle TreeParent::AddSpacing()
{
    return AddChild<Spacing>();
}


lua::ImguiHandle TreeParent::AddDummy(float width, float height)
{
    auto txt = AddChild<Dummy>();
    txt->Width = width;
    txt->Height = height;
    return txt;
}


lua::ImguiHandle TreeParent::AddNewLine()
{
    return AddChild<NewLine>();
}


lua::ImguiHandle TreeParent::AddSeparator()
{
    return AddChild<Separator>();
}


lua::ImguiHandle TreeParent::AddCheckbox(char const* label, std::optional<bool> checked)
{
    auto e = AddChild<Checkbox>();
    e->Label = label;
    if (checked) e->Checked = *checked;
    return e;
}


lua::ImguiHandle TreeParent::AddRadioButton(char const* label, std::optional<bool> active)
{
    auto e = AddChild<RadioButton>();
    e->Label = label;
    if (active) e->Active = *active;
    return e;
}


lua::ImguiHandle TreeParent::AddInputText(char const* label, std::optional<STDString> value)
{
    auto e = AddChild<InputText>();
    e->Label = label;
    if (value) {
        e->SetText(*value);
    }

    return e;
}


lua::ImguiHandle TreeParent::AddCombo(char const* label)
{
    auto e = AddChild<Combo>();
    e->Label = label;
    return e;
}


lua::ImguiHandle TreeParent::AddDrag(char const* label, std::optional<float> value, std::optional<float> min, std::optional<float> max)
{
    auto e = AddChild<DragScalar>();
    e->Label = label;
    if (value) e->Value = glm::vec4(*value);
    if (min) e->Min = glm::vec4(*min);
    if (max) e->Max = glm::vec4(*max);
    return e;
}


lua::ImguiHandle TreeParent::AddDragInt(char const* label, std::optional<int> value, std::optional<int> min, std::optional<int> max)
{
    auto e = AddChild<DragInt>();
    e->Label = label;
    if (value) e->Value = glm::ivec4(*value);
    if (min) e->Min = glm::ivec4(*min);
    if (max) e->Max = glm::ivec4(*max);
    return e;
}


lua::ImguiHandle TreeParent::AddSlider(char const* label, std::optional<float> value, std::optional<float> min, std::optional<float> max)
{
    auto e = AddChild<SliderScalar>();
    e->Label = label;
    if (value) e->Value = glm::vec4(*value);
    if (min) e->Min = glm::vec4(*min);
    if (max) e->Max = glm::vec4(*max);
    return e;
}


lua::ImguiHandle TreeParent::AddSliderInt(char const* label, std::optional<int> value, std::optional<int> min, std::optional<int> max)
{
    auto e = AddChild<SliderInt>();
    e->Label = label;
    if (value) e->Value = glm::ivec4(*value);
    if (min) e->Min = glm::ivec4(*min);
    if (max) e->Max = glm::ivec4(*max);
    return e;
}


lua::ImguiHandle TreeParent::AddInputScalar(char const* label, std::optional<float> value)
{
    auto e = AddChild<InputScalar>();
    e->Label = label;
    if (value) e->Value = glm::vec4(*value);
    return e;
}


lua::ImguiHandle TreeParent::AddInputInt(char const* label, std::optional<int> value)
{
    auto e = AddChild<InputInt>();
    e->Label = label;
    if (value) e->Value = glm::ivec4(*value);
    return e;
}


lua::ImguiHandle TreeParent::AddColorEdit(char const* label, std::optional<glm::vec3> value)
{
    auto e = AddChild<ColorEdit>();
    e->Label = label;
    if (value) e->Color = glm::vec4(*value, 1.0f);
    return e;
}


lua::ImguiHandle TreeParent::AddColorPicker(char const* label, std::optional<glm::vec3> value)
{
    auto e = AddChild<ColorPicker>();
    e->Label = label;
    if (value) e->Color = glm::vec4(*value, 1.0f);
    return e;
}


lua::ImguiHandle TreeParent::AddProgressBar()
{
    return AddChild<ProgressBar>();
}

lua::ImguiHandle TreeParent::AddCanvas(float width, float height)
{
    auto canvas = AddChild<Canvas>();
    canvas->Size = glm::vec2(width, height);
    return canvas;
}


bool TreeParent::RemoveChild(lua::ImguiHandle child)
{
    auto it = Children.find(child.Handle);
    if (it != Children.end()) {
        Children.erase(it);
        return Manager->DestroyRenderable(child.Handle);
    } else {
        return false;
    }
}

bool TreeParent::DetachChild(lua::ImguiHandle child)
{
    auto it = Children.find(child.Handle);
    if (it != Children.end()) {
        Children.erase(it);
        auto ele = Manager->GetRenderable(child.Handle);
        if (ele != nullptr) {
            ele->Parent = InvalidHandle;
            return true;
        } else {
            return false;
        }
    } else {
        return false;
    }
}

bool TreeParent::AttachChild(lua::ImguiHandle child)
{
    auto ele = Manager->GetRenderable(child.Handle);
    if (ele == nullptr) {
        ERR("Tried to attach nonexistent child UI element");
        return false;
    }
    
    if (ele->Parent != InvalidHandle) {
        ERR("Element is already attached to a parent");
        return false;
    }

    ele->Parent = Handle;
    Children.push_back(ele->Handle);
    return true;
}

void TreeParent::RemoveAllChildren()
{
    for (auto child : Children) {
        auto ele = Manager->GetRenderable(child);
        if (ele) {
            ele->Parent = InvalidHandle;
            Manager->DestroyRenderable(child);
        }
    }

    Children.clear();
}

// Lua helper for making a copy of children without returning a reference to the internal child list.
// Needed until Lua read-only container proxies are added
Array<lua::ImguiHandle> TreeParent::GetChildren() const
{
    Array<lua::ImguiHandle> handles;
    for (auto h : Children) {
        handles.push_back(lua::ImguiHandle(h));
    }
    return handles;
}

void WindowBase::SetPos(glm::vec2 pos, std::optional<GuiCond> cond, std::optional<glm::vec2> pivot)
{
    req_.Pos = WindowRenderRequests::SetPos { 
        ToImVec(pos),
        ToImVec(pivot),
        cond ? (ImGuiCond )*cond : ImGuiCond_Always
    };
}

void WindowBase::SetSize(glm::vec2 size, std::optional<GuiCond> cond)
{
    req_.Size = WindowRenderRequests::SetSize{ ToImVec(size), cond ? (ImGuiCond)*cond : ImGuiCond_Always };
}

void WindowBase::SetSizeConstraints(std::optional<glm::vec2> size_min, std::optional<glm::vec2> size_max)
{
    if (size_min || size_max) {
        req_.SizeConstraints = WindowRenderRequests::SetSizeConstraints{ 
            ToImVec(size_min),
            ToImVec(size_max)
        };
    } else {
        req_.SizeConstraints = {};
    }
}

void WindowBase::SetContentSize(std::optional<glm::vec2> size)
{
    req_.ContentSize = size ? std::optional<ImVec2>(ToImVec(*size)) : std::optional<ImVec2>{};
}

void WindowBase::SetCollapsed(bool collapsed, std::optional<GuiCond> cond)
{
    req_.Collapsed = WindowRenderRequests::SetCollapsed{ collapsed, cond ? (ImGuiCond)*cond : ImGuiCond_Always };
}

void WindowBase::SetFocus()
{
    req_.Focus = true;
}

void WindowBase::SetScroll(std::optional<glm::vec2> scroll)
{
    req_.Scroll = scroll ? std::optional<ImVec2>(ToImVec(*scroll)) : std::optional<ImVec2>{};
}

void WindowBase::SetScrollPixels(glm::vec2 scroll)
{
    scrollPixels_ = scroll;
}

void WindowBase::SetOverflow(std::optional<STDString> x, std::optional<STDString> y)
{
    auto parse = [](std::optional<STDString> const& value) {
        if (value == "visible") return Overflow::Visible;
        if (value == "hidden") return Overflow::Hidden;
        if (value == "clip") return Overflow::Clip;
        if (value == "auto") return Overflow::Auto;
        if (value == "scroll") return Overflow::Scroll;
        return Overflow::Legacy;
    };
    overflowX_ = parse(x);
    overflowY_ = parse(y);
}

ImGuiWindowFlags WindowBase::OverflowFlags() const
{
    auto flags = (ImGuiWindowFlags)Flags;
    if (overflowX_ == Overflow::Legacy && overflowY_ == Overflow::Legacy) return flags;
    flags &= ~(ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_HorizontalScrollbar
        | ImGuiWindowFlags_AlwaysHorizontalScrollbar | ImGuiWindowFlags_AlwaysVerticalScrollbar);

    bool verticalAuto = overflowY_ == Overflow::Auto;
    bool verticalForced = overflowY_ == Overflow::Scroll;
    bool horizontalAuto = overflowX_ == Overflow::Auto;
    bool horizontalForced = overflowX_ == Overflow::Scroll;
    if (!verticalAuto && !verticalForced) flags |= ImGuiWindowFlags_NoScrollbar;
    if (verticalForced) flags |= ImGuiWindowFlags_AlwaysVerticalScrollbar;
    if (horizontalAuto) flags |= ImGuiWindowFlags_HorizontalScrollbar;
    if (horizontalForced || (horizontalAuto && !verticalAuto && !verticalForced && LastScrollMax.x > 0.0f)) {
        flags |= ImGuiWindowFlags_AlwaysHorizontalScrollbar;
    }
    if (!horizontalAuto && !horizontalForced && !verticalAuto && !verticalForced) {
        flags |= ImGuiWindowFlags_NoScrollWithMouse;
    }
    return flags;
}

void WindowBase::SetBgAlpha(std::optional<float> alpha)
{
    req_.BgAlpha = alpha;
}

void WindowBase::BeginDrawingWindow()
{
    auto window = ImGui::GetCurrentWindow();
    if (GetType() != IMGUIObjectType::ChildWindow || !window->ParentWindow
        || (overflowX_ != Overflow::Visible && overflowY_ != Overflow::Visible)) return;
    auto clip = window->ClipRect;
    auto const& parentClip = window->ParentWindow->ClipRect;
    if (overflowX_ == Overflow::Visible) {
        clip.Min.x = parentClip.Min.x;
        clip.Max.x = parentClip.Max.x;
    }
    if (overflowY_ == Overflow::Visible) {
        clip.Min.y = parentClip.Min.y;
        clip.Max.y = parentClip.Max.y;
    }
    ImGui::PushClipRect(clip.Min, clip.Max, false);
    overflowClipPushed_ = true;
}

static ImGuiID OverflowWheelMarker()
{
    static auto const marker = ImHashStr("##GateKitOverflowWheelChaining");
    return marker;
}

void WindowBase::EndDrawingWindow()
{
    if (overflowClipPushed_) {
        ImGui::PopClipRect();
        overflowClipPushed_ = false;
    }
    auto size = ImGui::GetWindowSize();
    LastSize = glm::vec2(size.x, size.y);
    auto pos = ImGui::GetWindowPos();
    LastPosition = glm::vec2(pos.x, pos.y);
    if (GetType() == IMGUIObjectType::Window) {
        LastRect = glm::vec4(pos.x, pos.y, pos.x + size.x, pos.y + size.y);
    }
    LastScroll = glm::vec2(ImGui::GetScrollX(), ImGui::GetScrollY());
    LastScrollMax = glm::vec2(ImGui::GetScrollMaxX(), ImGui::GetScrollMaxY());
    if (overflowX_ == Overflow::Clip || overflowX_ == Overflow::Visible) LastScrollMax.x = 0.0f;
    if (overflowY_ == Overflow::Clip || overflowY_ == Overflow::Visible) LastScrollMax.y = 0.0f;
    // ImGui chooses the wheel recipient before the next Begin, using its previous scroll bounds.
    // Keep the measured limits for programmatic hidden-axis scrolls and let the parent take the wheel.
    auto window = ImGui::GetCurrentWindow();
    if (GetType() == IMGUIObjectType::ChildWindow
        && (overflowX_ != Overflow::Legacy || overflowY_ != Overflow::Legacy)) {
        window->StateStorage.SetInt(OverflowWheelMarker(), ImGui::GetFrameCount());
    }
    if (overflowX_ == Overflow::Hidden || overflowX_ == Overflow::Clip || overflowX_ == Overflow::Visible) window->ScrollMax.x = 0.0f;
    if (overflowY_ == Overflow::Hidden || overflowY_ == Overflow::Clip || overflowY_ == Overflow::Visible) window->ScrollMax.y = 0.0f;
    Focused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
    Hovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows);
}

void WindowBase::ProcessRenderSettings(DrawingContext& context)
{
    if (req_.Pos) {
        ImGui::SetNextWindowPos(req_.Pos->Pos, req_.Pos->Cond, req_.Pos->Pivot);
        req_.Pos = {};
    }

    if (req_.Size) {
        ImGui::SetNextWindowSize(context.Scale(req_.Size->Size), req_.Size->Cond);
        req_.Size = {};
    }

    if (req_.SizeConstraints) {
        // Not reset: ImGui takes constraints for the next Begin() only, so they are given every frame.
        // A side without a maximum is unlimited (it used to be 0, which collapsed the window).
        auto sizeMax = context.Scale(req_.SizeConstraints->SizeMax);
        if (req_.SizeConstraints->SizeMax.x <= 0.0f) sizeMax.x = FLT_MAX;
        if (req_.SizeConstraints->SizeMax.y <= 0.0f) sizeMax.y = FLT_MAX;
        ImGui::SetNextWindowSizeConstraints(context.Scale(req_.SizeConstraints->SizeMin), sizeMax);
    }

    if (req_.ContentSize) {
        ImGui::SetNextWindowContentSize(context.Scale(*req_.ContentSize));
        req_.ContentSize = {};
    }

    auto scroll = scrollPixels_ ? ToImVec(*scrollPixels_) : req_.Scroll ? context.Scale(*req_.Scroll) : ImVec2(-1.0f, -1.0f);
    if (overflowX_ == Overflow::Clip || overflowX_ == Overflow::Visible) scroll.x = 0.0f;
    if (overflowY_ == Overflow::Clip || overflowY_ == Overflow::Visible) scroll.y = 0.0f;
    if (overflowX_ == Overflow::Hidden && scroll.x < 0.0f) scroll.x = LastScroll.x;
    if (overflowY_ == Overflow::Hidden && scroll.y < 0.0f) scroll.y = LastScroll.y;
    if (scroll.x >= 0.0f || scroll.y >= 0.0f) ImGui::SetNextWindowScroll(scroll);
    req_.Scroll.reset();
    scrollPixels_.reset();

    if (req_.Collapsed) {
        ImGui::SetNextWindowCollapsed(req_.Collapsed->Collapsed, req_.Collapsed->Cond);
        req_.Collapsed = {};
    }

    if (req_.Focus) {
        ImGui::SetNextWindowFocus();
        req_.Focus = false;
    }

    if (req_.BgAlpha) {
        // Not reset: ImGui wants the alpha every frame, so a one-shot request would only last one frame
        ImGui::SetNextWindowBgAlpha(*req_.BgAlpha);
    }
}

bool Window::BeginRender(DrawingContext& context)
{
    if (!Open || (Label.empty() && IDContext.empty())) return false;

    ProcessRenderSettings(context);

    bool wasOpen = Open;
    context.PushScaling(Scaling);
    bool renderChildren = ImGui::Begin(Label.c_str(), Closeable ? &Open : nullptr, OverflowFlags());

    rendering_ = true;
    if (wasOpen && !Open && OnClose) {
        Manager->GetEventQueue().Call(OnClose, lua::ImguiHandle(Handle));
    }

    BeginDrawingWindow();

    if (renderChildren && decoration_ && decoration_->Any()) {
        // Behind the contents, over the window's own background; the title and menu bars stay as they are
        auto window = ImGui::GetCurrentWindow();
        auto min = window->Pos;
        auto max = ImVec2(window->Pos.x + window->Size.x, window->Pos.y + window->Size.y);
        min.y += window->TitleBarHeight + window->MenuBarHeight;
        auto drawList = ImGui::GetWindowDrawList();
        drawList->PushClipRect(min, max, false);
        decoration_->Draw(drawList, min, max, context.Scale(1.0f), false);
        drawList->PopClipRect();
    }

    return renderChildren;
}

void Window::EndRender(DrawingContext& context)
{
    if (rendering_) {
        EndDrawingWindow();
        ImGui::End();
        context.PopScaling();
        rendering_ = false;
    }
}

lua::ImguiHandle Window::AddMainMenu()
{
    if (!MainMenu) {
        MainMenu = AddChild<MenuBar>();
        Flags |= GuiWindowFlags::MenuBar;
    }

    return MainMenu;
}

bool MenuBar::BeginRender(DrawingContext& context)
{
    rendering_ = ImGui::BeginMenuBar();
    return rendering_;
}

void MenuBar::EndRender(DrawingContext& context)
{
    if (rendering_) {
        ImGui::EndMenuBar();
        rendering_ = false;
    }
}

bool Menu::BeginRender(DrawingContext& context)
{
    rendering_ = ImGui::BeginMenu(Label.c_str());
    return rendering_;
}

void Menu::EndRender(DrawingContext& context)
{
    if (rendering_) {
        ImGui::EndMenu();
        rendering_ = false;
    }
}

lua::ImguiHandle Menu::AddItem(char const* label, std::optional<char const*> shortcut)
{
    auto menu = AddChild<MenuItem>();
    menu->Label = label;
    if (shortcut) menu->Shortcut = shortcut;
    return menu;
}

void MenuItem::StyledRender(DrawingContext& context)
{
    if (ImGui::MenuItem(Label.c_str(), Shortcut ? Shortcut->c_str() : nullptr, false, Enabled) && OnClick) {
        Manager->GetEventQueue().Call(OnClick, lua::ImguiHandle(Handle));
    }
}

bool MenuItem::OverridesClickEvent() const
{
    return true;
}

bool Group::BeginRender(DrawingContext& context)
{
    ImGui::BeginGroup();
    return true;
}


void Group::EndRender(DrawingContext& context)
{
    ImGui::EndGroup();
}


bool CollapsingHeader::BeginRender(DrawingContext& context)
{
    if (open_) {
        ImGui::SetNextItemOpen(open_->Open, open_->Cond);
        open_ = {};
    }

    Open = ImGui::CollapsingHeader(Label.c_str(), (ImGuiTreeNodeFlags)Flags);

    if (ImGui::IsItemToggledOpen()) {
        if (Open && OnExpand) {
            Manager->GetEventQueue().Call(OnExpand, lua::ImguiHandle(Handle));
        } else if (!Open && OnCollapse) {
            Manager->GetEventQueue().Call(OnCollapse, lua::ImguiHandle(Handle));
        }
    }

    return Open;
}

void CollapsingHeader::EndRender(DrawingContext& context)
{}

void CollapsingHeader::SetOpen(bool open, std::optional<GuiCond> cond)
{
    open_ = SetOpenRequest{
        .Open = open,
        .Cond = cond ? (ImGuiCond)*cond : ImGuiCond_Once
    };
}


bool TabBar::BeginRender(DrawingContext& context)
{
    rendering_ = ImGui::BeginTabBar(Label.c_str(), (ImGuiTabBarFlags)Flags);
    return rendering_;
}

void TabBar::EndRender(DrawingContext& context)
{
    if (rendering_) ImGui::EndTabBar();
    rendering_ = false;
}

lua::ImguiHandle TabBar::AddTabItem(char const* label)
{
    auto btn = AddChild<TabItem>();
    btn->Label = label;
    return btn;
}


bool TabItem::BeginRender(DrawingContext& context)
{
    rendering_ = ImGui::BeginTabItem(Label.c_str(), nullptr, (ImGuiTabItemFlags)Flags);
    return rendering_;
}

void TabItem::EndRender(DrawingContext& context)
{
    if (rendering_) ImGui::EndTabItem();
    rendering_ = false;
}


bool Tree::BeginRender(DrawingContext& context)
{
    if (open_) {
        ImGui::SetNextItemOpen(open_->Open, open_->Cond);
        open_ = {};
    }

    rendering_ = ImGui::TreeNodeEx(Label.c_str(), (ImGuiTreeNodeFlags)Flags);

    if (ImGui::IsItemToggledOpen()) {
        if (rendering_ && OnExpand) {
            Manager->GetEventQueue().Call(OnExpand, lua::ImguiHandle(Handle));
        } else if (!rendering_ && OnCollapse) {
            Manager->GetEventQueue().Call(OnCollapse, lua::ImguiHandle(Handle));
        }
    }

    return rendering_;
}

void Tree::EndRender(DrawingContext& context)
{
    if (rendering_ && !(Flags & GuiTreeNodeFlags::NoTreePushOnOpen)) {
        ImGui::TreePop();
    }
    rendering_ = false;
}

void Tree::SetOpen(bool open, std::optional<GuiCond> cond)
{
    open_ = SetOpenRequest{
        .Open = open,
        .Cond = cond ? (ImGuiCond)*cond : ImGuiCond_Once
    };
}

void Table::UpdateSorting()
{
    auto sorting = ImGui::TableGetSortSpecs();

    if (!needsSortingUpdate_ && !(sorting && sorting->SpecsDirty)) {
        return;
    }

    Sorting.clear();
    if (sorting) {
        for (int i = 0; i < sorting->SpecsCount; i++) {
            auto const& spec = sorting->Specs[i];
            Sorting.push_back(SortSpec{
                .ColumnIndex = spec.ColumnIndex,
                .Direction = (GuiSortDirection)spec.SortDirection
            });
        }
    }

    if (sorting && sorting->SpecsDirty) {
        sorting->SpecsDirty = false;
        if (OnSortChanged) {
            Manager->GetEventQueue().Call(OnSortChanged, lua::ImguiHandle(Handle));
        }
    }

    needsSortingUpdate_ = false;
}

void Table::StyledRender(DrawingContext& context)
{
    if (OptimizedDraw) {
        if (BeginRender(context)) {
            ImGuiListClipper clipper;
            clipper.Begin(Children.size());
            while (clipper.Step()) {
                for (auto row = clipper.DisplayStart; row < clipper.DisplayEnd; row++) {
                    auto child = Manager->GetRenderable(Children[row]);
                    if (child) {
                        child->Render(context);
                    }
                }
            }
        }

        EndRender(context);
    } else {
        // IMGUI crashes when rendering cells with Columns == 0
        if (std::max(Columns, ColumnDefs.size()) > 0) {
            TreeParent::StyledRender(context);
        }
    }
}

bool Table::BeginRender(DrawingContext& context)
{
    // Handle possible discrepancy between Columns and # of items in ColumnDefs (use whichever is higher).
    // IMGUI will crash if we try to add more columns than the col count in BeginTable()
    auto cols = std::max(Columns, ColumnDefs.size());

    rendering_ = ImGui::BeginTable(Label.c_str(), (int)cols, (ImGuiTableFlags)Flags, context.Scale(ToImVec(Size)), InnerWidth);

    if (rendering_) {
        for (auto const& def : ColumnDefs) {
            ImGui::TableSetupColumn(def.Name.c_str(), (ImGuiTableColumnFlags)def.Flags, context.Scale(def.Width));
        }

        if (FreezeRows || FreezeCols) ImGui::TableSetupScrollFreeze((int)FreezeCols, (int)FreezeRows);
        if (ShowHeader && AngledHeader) ImGui::TableAngledHeadersRow();
        if (ShowHeader) ImGui::TableHeadersRow();
        UpdateSorting();
    }

    return rendering_;
}

void Table::EndRender(DrawingContext& context)
{
    if (rendering_) ImGui::EndTable();
    rendering_ = false;
}

void Table::AddColumn(char const* name, std::optional<GuiTableColumnFlags> flags, std::optional<float> width)
{
    ColumnDefs.push_back(ColumnDefinition{
        name, flags ? *flags : GuiTableColumnFlags(0), width ? *width : 0.0f
    });
}

lua::ImguiHandle Table::AddRow()
{
    return AddChild<TableRow>();
}


bool TableRow::BeginRender(DrawingContext& context)
{
    ImGui::TableNextRow((ImGuiTableRowFlags)Flags, context.Scale(MinHeight));
    return true;
}

void TableRow::EndRender(DrawingContext& context)
{
    if (GImGui->CurrentTable && GImGui->CurrentTable->IsInsideRow) {
        ImGui::TableEndRow(GImGui->CurrentTable);
    }
}

lua::ImguiHandle TableRow::AddCell()
{
    return AddChild<TableCell>();
}


bool TableCell::BeginRender(DrawingContext& context)
{
    ImGui::TableNextColumn();
    return true;
}

void TableCell::EndRender(DrawingContext& context)
{
}


bool Tooltip::BeginRender(DrawingContext& context)
{
    // BeginItemTooltip() doesn't consume next window settings so we need to set them conditionally
    if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip)) {
        ProcessRenderSettings(context);
        rendering_ = ImGui::BeginTooltipEx(ImGuiTooltipFlags_None, (ImGuiWindowFlags)Flags);
    } else {
        rendering_ = false;
    }

    if (rendering_) {
        BeginDrawingWindow();
    }
    
    return rendering_;
}


void Tooltip::EndRender(DrawingContext& context)
{
    if (rendering_) {
        EndDrawingWindow();
        ImGui::EndTooltip();
    }
    rendering_ = false;
}


bool Popup::BeginRender(DrawingContext& context)
{
    if (requestOpen_) {
        ImGui::OpenPopup(Label.c_str(), (ImGuiPopupFlags)openFlags_);
        requestOpen_ = false;
    }

    ProcessRenderSettings(context);
    rendering_ = ImGui::BeginPopup(Label.c_str(), OverflowFlags());

    if (rendering_) {
        BeginDrawingWindow();
    }

    return rendering_;
}


void Popup::EndRender(DrawingContext& context)
{
    if (rendering_) {
        EndDrawingWindow();
        ImGui::EndPopup();
    }
    rendering_ = false;
}


void Popup::Open(std::optional<GuiPopupFlags> flags)
{
    requestOpen_ = true;
    openFlags_ = flags.value_or((GuiPopupFlags)0);
}


bool ChildWindow::BeginRender(DrawingContext& context)
{
    ImGuiID id = ImGui::GetCurrentWindow()->GetID(Label.c_str());
    ProcessRenderSettings(context);
    auto rendering = ImGui::BeginChildEx(Label.c_str(), id, context.Scale(ToImVec(Size)), (ImGuiChildFlags)ChildFlags, OverflowFlags());

    if (rendering) {
        BeginDrawingWindow();
    }

    return rendering;
}


void ChildWindow::EndRender(DrawingContext& context)
{
    EndDrawingWindow();
    ImGui::EndChild();
}


void Image::StyledRender(DrawingContext& context)
{
    auto texture = ImageData.PrepareRender();
    if (texture) {
        ImGui::ImageWithBg(
            texture,
            context.Scale(ImageData.Size),
            ToImVec(ImageData.UV0),
            ToImVec(ImageData.UV1),
            ImVec4(0, 0, 0, 0),
            ToImVec(Tint)
        );
    }
}


void Text::StyledRender(DrawingContext& context)
{
    ImGui::TextUnformatted(Label.c_str(), Label.c_str() + Label.size());
}


void TextLink::StyledRender(DrawingContext& context)
{
    if (ImGui::TextLink(Label.c_str())) {
        if (OnClick) {
            Manager->GetEventQueue().Call(OnClick, lua::ImguiHandle(Handle));
        }
    }
}

bool TextLink::OverridesClickEvent() const
{
    return true;
}


void BulletText::StyledRender(DrawingContext& context)
{
    ImGui::BulletText("%s", Label.c_str());
}


void SeparatorText::StyledRender(DrawingContext& context)
{
    if (Label.empty()) {
        ImGui::Separator();
    } else {
        ImGui::SeparatorText(Label.c_str());
    }
}


void Spacing::StyledRender(DrawingContext& context)
{
    ImGui::Spacing();
}


void Dummy::StyledRender(DrawingContext& context)
{
    ImGui::Dummy(context.Scale(ImVec2(Width, Height)));
}


void NewLine::StyledRender(DrawingContext& context)
{
    ImGui::NewLine();
}


void Separator::StyledRender(DrawingContext& context)
{
    ImGui::Separator();
}


void Selectable::StyledRender(DrawingContext& context)
{
    if (ImGui::Selectable(Label.c_str(), &Selected, (ImGuiSelectableFlags)Flags, context.Scale(ToImVec(Size)))) {
        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) {
            if (OnDoubleClick) {
                Manager->GetEventQueue().Call(OnDoubleClick, lua::ImguiHandle(Handle));
            }
        } else {
            Selected = !Selected;
            if (OnClick) {
                Manager->GetEventQueue().Call(OnClick, lua::ImguiHandle(Handle));
            }
        }
    }
}

bool Selectable::OverridesClickEvent() const
{
    return true;
}


void Button::StyledRender(DrawingContext& context)
{
    if (ImGui::ButtonEx(Label.c_str(), context.Scale(ToImVec(Size)), (ImGuiButtonFlags)Flags)) {
        if (OnClick) {
            Manager->GetEventQueue().Call(OnClick, lua::ImguiHandle(Handle));
        }
    }
}

bool Button::OverridesClickEvent() const
{
    return true;
}


void ImageButton::StyledRender(DrawingContext& context)
{
    auto texture = Image.PrepareRender();
    if (!texture) return;

    auto id = ImGui::GetCurrentWindow()->GetID(Label.c_str());
    if (ImGui::ImageButtonEx(id, texture, context.Scale(ToImVec(Image.Size)), ToImVec(Image.UV0), ToImVec(Image.UV1), ToImVec(Background), ToImVec(Tint), (ImGuiButtonFlags)Flags)) {
        if (OnClick) {
            Manager->GetEventQueue().Call(OnClick, lua::ImguiHandle(Handle));
        }
    }
}

bool ImageButton::OverridesClickEvent() const
{
    return true;
}


void Checkbox::StyledRender(DrawingContext& context)
{
    if (ImGui::Checkbox(Label.c_str(), &Checked)) {
        if (OnChange) {
            Manager->GetEventQueue().Call(OnChange, lua::ImguiHandle(Handle), Checked);
        }
    }
}


void RadioButton::StyledRender(DrawingContext& context)
{
    if (ImGui::RadioButton(Label.c_str(), Active)) {
        if (OnChange) {
            Manager->GetEventQueue().Call(OnChange, lua::ImguiHandle(Handle), Active);
        }
    }
}


InputText::InputText()
{}


int InputTextCallback(ImGuiInputTextCallbackData* data)
{
    auto input = static_cast<InputText*>(data->UserData);
    switch (data->EventFlag) {
    case ImGuiInputTextFlags_CallbackResize:
        input->Text.resize(std::min(data->BufTextLen, (int)InputText::MaxSize));
        data->Buf = input->Text.data();
        data->BufSize = input->Text.capacity() + 1;
        break;

    case ImGuiInputTextFlags_CallbackHistory:
        if (input->OnHistory) {
            input->Manager->GetEventQueue().Call(input->OnHistory, lua::ImguiHandle(input->Handle),
                data->EventKey == ImGuiKey_UpArrow ? -1 : 1);
        }
        break;

    case ImGuiInputTextFlags_CallbackCompletion:
        if (input->OnCompletion) {
            input->Manager->GetEventQueue().Call(input->OnCompletion, lua::ImguiHandle(input->Handle), data->CursorPos);
        }
        break;

    case ImGuiInputTextFlags_CallbackAlways:
        if (input->PendingCursorPos) {
            data->CursorPos = std::clamp(*input->PendingCursorPos, 0, data->BufTextLen);
            data->ClearSelection();
            input->PendingCursorPos = {};
        }

        if (input->PendingSelection) {
            data->SelectionStart = std::clamp(input->PendingSelection->first, 0, data->BufTextLen);
            data->SelectionEnd = std::clamp(input->PendingSelection->second, 0, data->BufTextLen);
            data->CursorPos = data->SelectionEnd;
            input->PendingSelection = {};
        }

        input->CursorPos = data->CursorPos;
        input->SelectionStart = data->SelectionStart;
        input->SelectionEnd = data->SelectionEnd;
        break;
    }

    return 0;
}

void InputText::StyledRender(DrawingContext& context)
{
    if (reloadText_) {
        auto id = ImGui::GetCurrentWindow()->GetID(Label.c_str());
        auto state = ImGui::GetInputTextState(id);
        if (state != nullptr && (state->Flags & ImGuiInputTextFlags_ReadOnly) == 0) {
            state->ReloadUserBufAndKeepSelection();
        }
        reloadText_ = false;
    }

    auto flags = (ImGuiInputTextFlags)Flags | ImGuiInputTextFlags_CallbackResize | ImGuiInputTextFlags_CallbackAlways;
    // The history and completion callbacks take the Up/Down and Tab keys away from the field,
    // so they are only requested when a handler wants them
    if (OnHistory) flags |= ImGuiInputTextFlags_CallbackHistory;
    if (OnCompletion) flags |= ImGuiInputTextFlags_CallbackCompletion;
    if (ImGui::InputTextEx(Label.c_str(), Hint ? Hint->c_str() : nullptr, Text.data(), Text.capacity()+1, context.Scale(ToImVec(SizeHint)), 
        flags, &InputTextCallback, this)) {

        if (OnChange) {
            Manager->GetEventQueue().Call(OnChange, lua::ImguiHandle(Handle), Text);
        }
    }
}

STDString InputText::GetText() const
{
    return Text;
}

void InputText::SetText(STDString text)
{
    Text = text;
    reloadText_ = true;
}

int InputText::GetCursorPos() const
{
    return CursorPos;
}

void InputText::SetCursorPos(int pos)
{
    PendingCursorPos = pos;
    PendingSelection = {};
}

void InputText::SetSelection(int start, int end)
{
    PendingSelection = std::make_pair(start, end);
    PendingCursorPos = {};
}


void Combo::StyledRender(DrawingContext& context)
{
    char const* preview = nullptr;
    if (SelectedIndex >= 0 && SelectedIndex < (int)Options.size()) {
        preview = Options[SelectedIndex].c_str();
    }

    if (ImGui::BeginCombo(Label.c_str(), preview, (ImGuiComboFlags)Flags)) {
        int selectedIndex = -1;

        int i = 0;
        for (auto const& val : Options) {
            bool selected = (SelectedIndex == i);
            if (ImGui::Selectable(val.c_str(), &selected)) {
                selectedIndex = i;
            }

            if (selected) {
                ImGui::SetItemDefaultFocus();
            }

            i++;
        }

        if (SelectedIndex != selectedIndex && selectedIndex != -1) {
            SelectedIndex = selectedIndex;
            if (OnChange) {
                Manager->GetEventQueue().Call(OnChange, lua::ImguiHandle(Handle), SelectedIndex);
            }
        }

        ImGui::EndCombo();
    }
}


DragScalar::DragScalar()
{
    // Compatibility with old IMGUI v1.32 behavior
    ItemFlags |= GuiItemFlags::LiveEditOnInputScalar;
}

void DragScalar::StyledRender(DrawingContext& context)
{
    if (ImGui::DragScalarN(Label.c_str(), ImGuiDataType_Float, &Value, Components, Speed, &Min, &Max, nullptr, (ImGuiSliderFlags)Flags)) {
        if (OnChange) {
            Manager->GetEventQueue().Call(OnChange, lua::ImguiHandle(Handle), Value);
        }
    }
}


void DragInt::StyledRender(DrawingContext& context)
{
    if (ImGui::DragScalarN(Label.c_str(), ImGuiDataType_S32, &Value, Components, Speed, &Min, &Max, nullptr, (ImGuiSliderFlags)Flags)) {
        if (OnChange) {
            Manager->GetEventQueue().Call(OnChange, lua::ImguiHandle(Handle), Value);
        }
    }
}


SliderScalar::SliderScalar()
{
    // Compatibility with old IMGUI v1.32 behavior
    ItemFlags |= GuiItemFlags::LiveEditOnInputScalar;
}

void SliderScalar::StyledRender(DrawingContext& context)
{
    if (Vertical) {
        if (ImGui::VSliderScalar(Label.c_str(), context.Scale(ToImVec(VerticalSize)), ImGuiDataType_Float, &Value, &Min, &Max, nullptr, (ImGuiSliderFlags)Flags)) {
            if (OnChange) {
                Manager->GetEventQueue().Call(OnChange, lua::ImguiHandle(Handle), Value);
            }
        }
    } else {
        if (ImGui::SliderScalarN(Label.c_str(), ImGuiDataType_Float, &Value, Components, &Min, &Max, nullptr, (ImGuiSliderFlags)Flags)) {
            if (OnChange) {
                Manager->GetEventQueue().Call(OnChange, lua::ImguiHandle(Handle), Value);
            }
        }
    }
}


void SliderInt::StyledRender(DrawingContext& context)
{
    if (Vertical) {
        if (ImGui::VSliderInt(Label.c_str(), context.Scale(ToImVec(VerticalSize)), &Value.x, Min.x, Max.x, nullptr, (ImGuiSliderFlags)Flags)) {
            if (OnChange) {
                Manager->GetEventQueue().Call(OnChange, lua::ImguiHandle(Handle), Value);
            }
        }
    } else {
        if (ImGui::SliderScalarN(Label.c_str(), ImGuiDataType_S32, &Value, Components, &Min, &Max, nullptr, (ImGuiSliderFlags)Flags)) {
            if (OnChange) {
                Manager->GetEventQueue().Call(OnChange, lua::ImguiHandle(Handle), Value);
            }
        }
    }
}


InputScalar::InputScalar()
{
    // Compatibility with old IMGUI v1.32 behavior
    ItemFlags |= GuiItemFlags::LiveEditOnInputScalar;
}

void InputScalar::StyledRender(DrawingContext& context)
{
    auto step = Step.has_value() ? &*Step : nullptr;
    if (ImGui::InputScalarN(Label.c_str(), ImGuiDataType_Float, &Value, Components, step, nullptr, nullptr, (ImGuiInputTextFlags)Flags)) {
        if (OnChange) {
            Manager->GetEventQueue().Call(OnChange, lua::ImguiHandle(Handle), Value);
        }
    }
}


void InputInt::StyledRender(DrawingContext& context)
{
    auto step = Step.has_value() ? &*Step : nullptr;
    if (ImGui::InputScalarN(Label.c_str(), ImGuiDataType_S32, &Value, Components, step, nullptr, nullptr, (ImGuiInputTextFlags)Flags)) {
        if (OnChange) {
            Manager->GetEventQueue().Call(OnChange, lua::ImguiHandle(Handle), Value);
        }
    }
}


void ColorEdit::StyledRender(DrawingContext& context)
{
    if (ImGui::ColorEdit4(Label.c_str(), &Color.x, (ImGuiColorEditFlags)Flags)) {
        if (OnChange) {
            Manager->GetEventQueue().Call(OnChange, lua::ImguiHandle(Handle), Color);
        }
    }
}


void ColorPicker::StyledRender(DrawingContext& context)
{
    if (ImGui::ColorPicker4(Label.c_str(), &Color.x, (ImGuiColorEditFlags)Flags)) {
        if (OnChange) {
            Manager->GetEventQueue().Call(OnChange, lua::ImguiHandle(Handle), Color);
        }
    }
}


void ProgressBar::StyledRender(DrawingContext& context)
{
    ImGui::ProgressBar(Value, context.Scale(ToImVec(Size)), Overlay.empty() ? nullptr : Overlay.c_str());
}


void Canvas::StyledRender(DrawingContext& context)
{
    auto size = context.Scale(Size);
    auto origin = ImGui::GetCursorScreenPos();
    // Reserves the area and makes the canvas an item (clicks, hover, LastRect)
    ImGui::InvisibleButton("##canvas", ImVec2(std::max(size.x, 1.0f), std::max(size.y, 1.0f)));

    if (commands_.empty() || !ImGui::IsItemVisible()) return;

    auto drawList = ImGui::GetWindowDrawList();
    auto scale = context.Scale(1.0f);
    auto at = [&](glm::vec2 const& p) { return ImVec2(origin.x + p.x * scale, origin.y + p.y * scale); };
    auto col = [](glm::vec4 const& c) { return ImGui::ColorConvertFloat4ToU32(ToImVec(c)); };

    drawList->PushClipRect(origin, ImVec2(origin.x + size.x, origin.y + size.y), true);

    for (auto const& cmd : commands_) {
        auto const& p = cmd.Points;
        switch (cmd.Type) {
        case CommandType::Line:
            drawList->AddLine(at(p[0]), at(p[1]), col(cmd.Color), cmd.A * scale);
            break;
        case CommandType::Rect:
            drawList->AddRect(at(p[0]), at(p[1]), col(cmd.Color), cmd.B * scale, cmd.A * scale);
            break;
        case CommandType::RectFilled:
            drawList->AddRectFilled(at(p[0]), at(p[1]), col(cmd.Color), cmd.B * scale);
            break;
        case CommandType::RectGradient:
            AddRectFilledGradient(drawList, at(p[0]), at(p[1]), cmd.Color, cmd.Color2, cmd.A, cmd.B * scale);
            break;
        case CommandType::Circle:
            drawList->AddCircle(at(p[0]), cmd.B * scale, col(cmd.Color), 0, cmd.A * scale);
            break;
        case CommandType::CircleFilled:
            drawList->AddCircleFilled(at(p[0]), cmd.B * scale, col(cmd.Color));
            break;
        case CommandType::Triangle:
            drawList->AddTriangle(at(p[0]), at(p[1]), at(p[2]), col(cmd.Color), cmd.A * scale);
            break;
        case CommandType::TriangleFilled:
            drawList->AddTriangleFilled(at(p[0]), at(p[1]), at(p[2]), col(cmd.Color));
            break;
        case CommandType::Bezier:
            drawList->AddBezierCubic(at(p[0]), at(p[1]), at(p[2]), at(p[3]), col(cmd.Color), cmd.A * scale);
            break;
        case CommandType::Polyline:
            for (auto const& point : cmd.Path) {
                drawList->PathLineTo(at(point));
            }
            drawList->PathStroke(col(cmd.Color), cmd.A * scale, cmd.Closed ? ImDrawFlags_Closed : 0);
            break;
        case CommandType::Text:
            drawList->AddText(at(p[0]), col(cmd.Color), cmd.Text.data(), cmd.Text.data() + cmd.Text.size());
            break;
        case CommandType::Image:
            if (cmd.Image && cmd.Image->IsValid()) {
                auto texture = cmd.Image->PrepareRender();
                if (texture) {
                    drawList->AddImage(texture, at(p[0]), at(p[1]), ToImVec(p[2]), ToImVec(p[3]), col(cmd.Color));
                }
            }
            break;
        }
    }

    drawList->PopClipRect();
}

void Canvas::Clear()
{
    commands_.clear();
}

void Canvas::AddLine(glm::vec2 from, glm::vec2 to, glm::vec4 color, std::optional<float> thickness)
{
    Command cmd;
    cmd.Type = CommandType::Line;
    cmd.Points = { from, to };
    cmd.Color = color;
    cmd.A = thickness ? *thickness : 1.0f;
    commands_.push_back(cmd);
}

void Canvas::AddRect(glm::vec2 min, glm::vec2 max, glm::vec4 color, std::optional<float> rounding, std::optional<float> thickness)
{
    Command cmd;
    cmd.Type = CommandType::Rect;
    cmd.Points = { min, max };
    cmd.Color = color;
    cmd.A = thickness ? *thickness : 1.0f;
    cmd.B = rounding ? *rounding : 0.0f;
    commands_.push_back(cmd);
}

void Canvas::AddRectFilled(glm::vec2 min, glm::vec2 max, glm::vec4 color, std::optional<float> rounding)
{
    Command cmd;
    cmd.Type = CommandType::RectFilled;
    cmd.Points = { min, max };
    cmd.Color = color;
    cmd.B = rounding ? *rounding : 0.0f;
    commands_.push_back(cmd);
}

void Canvas::AddRectGradient(glm::vec2 min, glm::vec2 max, glm::vec4 from, glm::vec4 to, std::optional<float> angle, std::optional<float> rounding)
{
    Command cmd;
    cmd.Type = CommandType::RectGradient;
    cmd.Points = { min, max };
    cmd.Color = from;
    cmd.Color2 = to;
    cmd.A = angle ? *angle : 180.0f;
    cmd.B = rounding ? *rounding : 0.0f;
    commands_.push_back(cmd);
}

void Canvas::AddCircle(glm::vec2 center, float radius, glm::vec4 color, std::optional<float> thickness)
{
    Command cmd;
    cmd.Type = CommandType::Circle;
    cmd.Points = { center };
    cmd.Color = color;
    cmd.A = thickness ? *thickness : 1.0f;
    cmd.B = radius;
    commands_.push_back(cmd);
}

void Canvas::AddCircleFilled(glm::vec2 center, float radius, glm::vec4 color)
{
    Command cmd;
    cmd.Type = CommandType::CircleFilled;
    cmd.Points = { center };
    cmd.Color = color;
    cmd.B = radius;
    commands_.push_back(cmd);
}

void Canvas::AddTriangle(glm::vec2 a, glm::vec2 b, glm::vec2 c, glm::vec4 color, std::optional<float> thickness)
{
    Command cmd;
    cmd.Type = CommandType::Triangle;
    cmd.Points = { a, b, c };
    cmd.Color = color;
    cmd.A = thickness ? *thickness : 1.0f;
    commands_.push_back(cmd);
}

void Canvas::AddTriangleFilled(glm::vec2 a, glm::vec2 b, glm::vec2 c, glm::vec4 color)
{
    Command cmd;
    cmd.Type = CommandType::TriangleFilled;
    cmd.Points = { a, b, c };
    cmd.Color = color;
    commands_.push_back(cmd);
}

void Canvas::AddBezier(glm::vec2 p1, glm::vec2 p2, glm::vec2 p3, glm::vec2 p4, glm::vec4 color, std::optional<float> thickness)
{
    Command cmd;
    cmd.Type = CommandType::Bezier;
    cmd.Points = { p1, p2, p3, p4 };
    cmd.Color = color;
    cmd.A = thickness ? *thickness : 1.0f;
    commands_.push_back(cmd);
}

void Canvas::AddPolyline(Array<glm::vec2> points, glm::vec4 color, std::optional<bool> closed, std::optional<float> thickness)
{
    Command cmd;
    cmd.Type = CommandType::Polyline;
    cmd.Color = color;
    cmd.A = thickness ? *thickness : 1.0f;
    cmd.Closed = closed && *closed;
    cmd.Path = points;
    commands_.push_back(cmd);
}

void Canvas::AddText(glm::vec2 pos, glm::vec4 color, STDString text)
{
    Command cmd;
    cmd.Type = CommandType::Text;
    cmd.Points = { pos };
    cmd.Color = color;
    cmd.Text = text;
    commands_.push_back(cmd);
}

// Draws a texture or atlas icon into a rectangle of the canvas. Returns false if it cannot be found.
bool Canvas::AddImage(FixedString iconOrTexture, glm::vec2 min, glm::vec2 max, std::optional<glm::vec4> tint,
    std::optional<glm::vec2> uv0, std::optional<glm::vec2> uv1)
{
    auto image = std::make_shared<ImageReference>();
    if (!image->Bind(iconOrTexture)) return false;

    Command cmd;
    cmd.Type = CommandType::Image;
    // uv0 / uv1 select a part of the image itself (0..1), whether it is a whole texture or an atlas icon
    auto span = image->UV1 - image->UV0;
    cmd.Points = { min, max,
        image->UV0 + (uv0 ? *uv0 : glm::vec2(0.0f)) * span,
        image->UV0 + (uv1 ? *uv1 : glm::vec2(1.0f)) * span };
    cmd.Color = tint ? *tint : glm::vec4(1.0f);
    cmd.Image = image;
    commands_.push_back(cmd);
    return true;
}

uint32_t Canvas::GetCommandCount() const
{
    return commands_.size();
}


IMGUIObjectPoolInterface::~IMGUIObjectPoolInterface() {}

IMGUIObjectManager::IMGUIObjectManager(lua::State& state)
    : eventQueue_(state, "IMGUI event")
{
    pools_[(unsigned)IMGUIObjectType::Window] = std::make_unique<IMGUIObjectPool<Window>>();
    pools_[(unsigned)IMGUIObjectType::ChildWindow] = std::make_unique<IMGUIObjectPool<ChildWindow>>();
    pools_[(unsigned)IMGUIObjectType::Group] = std::make_unique<IMGUIObjectPool<Group>>();
    pools_[(unsigned)IMGUIObjectType::CollapsingHeader] = std::make_unique<IMGUIObjectPool<CollapsingHeader>>();
    pools_[(unsigned)IMGUIObjectType::TabBar] = std::make_unique<IMGUIObjectPool<TabBar>>();
    pools_[(unsigned)IMGUIObjectType::TabItem] = std::make_unique<IMGUIObjectPool<TabItem>>();
    pools_[(unsigned)IMGUIObjectType::Tree] = std::make_unique<IMGUIObjectPool<Tree>>();
    pools_[(unsigned)IMGUIObjectType::Table] = std::make_unique<IMGUIObjectPool<Table>>();
    pools_[(unsigned)IMGUIObjectType::TableRow] = std::make_unique<IMGUIObjectPool<TableRow>>();
    pools_[(unsigned)IMGUIObjectType::TableCell] = std::make_unique<IMGUIObjectPool<TableCell>>();
    pools_[(unsigned)IMGUIObjectType::Tooltip] = std::make_unique<IMGUIObjectPool<Tooltip>>();
    pools_[(unsigned)IMGUIObjectType::Popup] = std::make_unique<IMGUIObjectPool<Popup>>();

    pools_[(unsigned)IMGUIObjectType::MenuBar] = std::make_unique<IMGUIObjectPool<MenuBar>>();
    pools_[(unsigned)IMGUIObjectType::Menu] = std::make_unique<IMGUIObjectPool<Menu>>();
    pools_[(unsigned)IMGUIObjectType::MenuItem] = std::make_unique<IMGUIObjectPool<MenuItem>>();

    pools_[(unsigned)IMGUIObjectType::Image] = std::make_unique<IMGUIObjectPool<Image>>();

    pools_[(unsigned)IMGUIObjectType::Text] = std::make_unique<IMGUIObjectPool<Text>>();
    pools_[(unsigned)IMGUIObjectType::TextLink] = std::make_unique<IMGUIObjectPool<TextLink>>();
    pools_[(unsigned)IMGUIObjectType::BulletText] = std::make_unique<IMGUIObjectPool<BulletText>>();
    pools_[(unsigned)IMGUIObjectType::SeparatorText] = std::make_unique<IMGUIObjectPool<SeparatorText>>();

    pools_[(unsigned)IMGUIObjectType::Spacing] = std::make_unique<IMGUIObjectPool<Spacing>>();
    pools_[(unsigned)IMGUIObjectType::Dummy] = std::make_unique<IMGUIObjectPool<Dummy>>();
    pools_[(unsigned)IMGUIObjectType::NewLine] = std::make_unique<IMGUIObjectPool<NewLine>>();
    pools_[(unsigned)IMGUIObjectType::Separator] = std::make_unique<IMGUIObjectPool<Separator>>();

    pools_[(unsigned)IMGUIObjectType::Selectable] = std::make_unique<IMGUIObjectPool<Selectable>>();
    pools_[(unsigned)IMGUIObjectType::Button] = std::make_unique<IMGUIObjectPool<Button>>();
    pools_[(unsigned)IMGUIObjectType::ImageButton] = std::make_unique<IMGUIObjectPool<ImageButton>>();
    pools_[(unsigned)IMGUIObjectType::Checkbox] = std::make_unique<IMGUIObjectPool<Checkbox>>();
    pools_[(unsigned)IMGUIObjectType::RadioButton] = std::make_unique<IMGUIObjectPool<RadioButton>>();
    pools_[(unsigned)IMGUIObjectType::InputText] = std::make_unique<IMGUIObjectPool<InputText>>();
    pools_[(unsigned)IMGUIObjectType::Combo] = std::make_unique<IMGUIObjectPool<Combo>>();

    pools_[(unsigned)IMGUIObjectType::DragScalar] = std::make_unique<IMGUIObjectPool<DragScalar>>();
    pools_[(unsigned)IMGUIObjectType::DragInt] = std::make_unique<IMGUIObjectPool<DragInt>>();
    pools_[(unsigned)IMGUIObjectType::SliderScalar] = std::make_unique<IMGUIObjectPool<SliderScalar>>();
    pools_[(unsigned)IMGUIObjectType::SliderInt] = std::make_unique<IMGUIObjectPool<SliderInt>>();
    pools_[(unsigned)IMGUIObjectType::InputScalar] = std::make_unique<IMGUIObjectPool<InputScalar>>();
    pools_[(unsigned)IMGUIObjectType::InputInt] = std::make_unique<IMGUIObjectPool<InputInt>>();

    pools_[(unsigned)IMGUIObjectType::ColorEdit] = std::make_unique<IMGUIObjectPool<ColorEdit>>();
    pools_[(unsigned)IMGUIObjectType::ColorPicker] = std::make_unique<IMGUIObjectPool<ColorPicker>>();

    pools_[(unsigned)IMGUIObjectType::ProgressBar] = std::make_unique<IMGUIObjectPool<ProgressBar>>();
    pools_[(unsigned)IMGUIObjectType::Canvas] = std::make_unique<IMGUIObjectPool<Canvas>>();
}

IMGUIObjectManager::~IMGUIObjectManager()
{
    Clear();
}

Renderable* IMGUIObjectManager::CreateRenderable(IMGUIObjectType type)
{
    auto obj = pools_[(unsigned)type]->Create();
    obj->Manager = this;

    if (type == IMGUIObjectType::Window) {
        windows_.push_back(obj->Handle);
    }

    return obj;
}

Renderable* IMGUIObjectManager::GetRenderable(HandleType handle)
{
    auto type = (handle >> 56);
    if (type > (unsigned)IMGUIObjectType::Max) return nullptr;
    return pools_[type]->Get(handle);
}

bool IMGUIObjectManager::DestroyRenderable(HandleType handle)
{
    auto type = (handle >> 56);
    if (type > (unsigned)IMGUIObjectType::Max) return false;
    auto destroyed = pools_[type]->Destroy(handle);
    if (destroyed) {
        if (type == (unsigned)IMGUIObjectType::Window) {
            auto it = windows_.find(handle);
            if (it != windows_.end()) {
                windows_.erase(it);
            }
        }
    }
    return destroyed;
}

void IMGUIObjectManager::Render(DrawingContext& context)
{
    OPTICK_EVENT(Optick::Category::Rendering);

#if defined(_DEBUG)
    GImGui->DebugItemPickerActive = ((debugTools_ & GuiDebugToolFlags::ItemPicker) != (GuiDebugToolFlags)0);
#endif

    if ((debugTools_ & GuiDebugToolFlags::Demo) != (GuiDebugToolFlags)0) {
        ImGui::ShowDemoWindow();
    }

    if ((debugTools_ & GuiDebugToolFlags::Metrics) != (GuiDebugToolFlags)0) {
        ImGui::ShowMetricsWindow();
    }

    if ((debugTools_ & GuiDebugToolFlags::DebugLog) != (GuiDebugToolFlags)0) {
        ImGui::ShowDebugLogWindow();
    }

    if ((debugTools_ & GuiDebugToolFlags::IDStack) != (GuiDebugToolFlags)0) {
        ImGui::ShowIDStackToolWindow();
    }

    if ((debugTools_ & GuiDebugToolFlags::StyleEditor) != (GuiDebugToolFlags)0) {
        ImGui::Begin("Style Editor", nullptr);
        ImGui::ShowStyleEditor();
        ImGui::End();
    }

    for (auto windowHandle : windows_) {
        auto window = GetRenderable(windowHandle);
        if (window) {
            window->Render(context);
        }
    }
}

void IMGUIObjectManager::ToggleDebugTools(GuiDebugToolFlags flags)
{
    debugTools_ = flags;
}

void IMGUIObjectManager::ClientUpdate()
{
    OPTICK_EVENT();
    eventQueue_.Flush();
}

void IMGUIObjectManager::Clear()
{
    // Copy to ensure we don't skip any windows since DestroyRenderable() deletes
    // from the windows_ array which can cause the loop to miss items
    Array<HandleType> windows = windows_;
    for (auto window : windows) {
        DestroyRenderable(window);
    }
    
    for (auto& pool : pools_) {
        pool->Clear();
    }
}

IMGUIManager::IMGUIManager(SDLManager& sdl)
    : sdl_(sdl)
{
    if (GetModuleHandleW(L"bg3_dx11.exe") == NULL) {
        renderer_ = std::make_unique<VulkanBackend>(*this);
    } else {
        renderer_ = std::make_unique<DX11Backend>(*this);
    }

    textureLoader_.BindRenderer(renderer_.get());
}

IMGUIManager::~IMGUIManager()
{
    DestroyUI();
}

void IMGUIManager::EnableHooks()
{
    renderer_->EnableHooks();
}

void IMGUIManager::DisableHooks()
{
    renderer_->DisableHooks();
}

void IMGUIManager::InitializeUI()
{
    if (initialized_) return;

    IMGUI_DEBUG("IMGUIManager::InitializeUI()");

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableGamepad;
#if !defined(NDEBUG)
    io.ConfigDebugIsDebuggerPresent = IsDebuggerPresent();
#endif
    io.ConfigDebugHighlightIdConflicts = gExtender->GetConfig().DeveloperMode;
    io.ConfigDebugIniSettings = gExtender->GetConfig().DeveloperMode;

    auto configPath = GetStaticSymbols().ToPath("imgui.ini", PathRootType::UserProfile);
    if (!configPath.empty()) {
        io.IniFilename = _strdup(configPath.c_str());
    }

    auto getClipboardText = GImGui->PlatformIO.Platform_GetClipboardTextFn;
    auto setClipboardText = GImGui->PlatformIO.Platform_SetClipboardTextFn;

    sdl_.InitializeUI();
    renderer_->InitializeUI();

    // Use native clipboard handler instead of SDL to prevent freezes when copying text
    GImGui->PlatformIO.Platform_GetClipboardTextFn = getClipboardText;
    GImGui->PlatformIO.Platform_SetClipboardTextFn = setClipboardText;

    UpdateStyle();

    LoadFont(GFS.strTiny, "", 24.0f);
    LoadFont(GFS.strSmall, "", 28.0f);
    LoadFont(GFS.strMedium, "", 32.0f);
    LoadFont(GFS.strDefault, "", 36.0f);
    LoadFont(GFS.strLarge, "", 40.0f);
    LoadFont(GFS.strBig, "", 44.0f);
    LoadFont(FixedString("GateKitBrand"), "Public/Game/GUI/Assets/Fonts/QuadraatOffcPro/QuadraatOffcPro-Bold.ttf", 28.0f);

    initialized_ = true;
}

void IMGUIManager::DestroyUI()
{
    if (!initialized_) return;

    IMGUI_DEBUG("IMGUIManager::DestroyUI()");

    initialized_ = false;
    renderer_->DestroyUI();
    sdl_.DestroyUI();
    GImGui->Viewports.clear();
    ImGui::DestroyContext();
}

void IMGUIManager::EnableUI(bool enabled)
{
    enableUI_ = enabled;
    IMGUI_DEBUG("IMGUIManager::EnableUI: %d", enabled ? 1 : 0);
}

void IMGUIManager::SetObjects(IMGUIObjectManager* objects)
{
    objects_ = objects;

    if (objects_ == nullptr) {
        renderer_->ClearFrame();
    }

    IMGUI_DEBUG("IMGUIManager::SetObjects() - Binding object manager");
}

bool IMGUIManager::LoadFont(FixedString const& name, char const* path, float size,
    char const* mergePath, uint32_t mergeFirst, uint32_t mergeLast)
{
    STDString merge = mergePath ? mergePath : "";
    auto curFont = fonts_.find(name);
    if (curFont != fonts_.end()
        && curFont->Value().Path == path
        && curFont->Value().SizePixels == size
        && curFont->Value().MergePath == merge
        && curFont->Value().MergeFirst == mergeFirst
        && curFont->Value().MergeLast == mergeLast) {
        return true;
    }

    FontData font{
        .Key = name,
        .Path = path,
        .SizePixels = size,
        .MergePath = merge,
        .MergeFirst = mergeFirst,
        .MergeLast = mergeLast
    };
    if (LoadFont(font)) {
        fonts_.set(name, font);
        return true;
    } else {
        return false;
    }
}

bool IMGUIManager::LoadFont(FontData& request)
{
    // Fonts are sized dynamically, so all sizes of the same font file can share one ImFont
    for (auto const& font : fonts_) {
        if (font.Value().Path == request.Path && font.Value().Font != nullptr
            && font.Value().MergePath == request.MergePath
            && font.Value().MergeFirst == request.MergeFirst
            && font.Value().MergeLast == request.MergeLast) {
            request.Font = font.Value().Font;
            return true;
        }
    }

    auto path = request.Path;
    auto const& language = GetStaticSymbols().GetGlobalSwitches()->Language;
    if (path.empty()) {
        if (language == "Korean") {
            path = "Public/Game/GUI/Assets/Fonts/NotoSerifKR-Regular.otf";
        } else if (language == "Japanese") {
            path = "Public/Game/GUI/Assets/Fonts/NotoSerifSC-Regular.otf";
        } else if (language == "Chinese" || language == "ChineseTraditional") {
            path = "Public/Game/GUI/Assets/Fonts/NotoSerifSC-Regular.otf";
        } else {
            path = "Public/Game/GUI/Assets/Fonts/QuadraatOffcPro/QuadraatOffcPro.ttf";
        }
    }

    auto blob = script::LoadExternalFile(path, PathRootType::Data);
    if (!blob) {
        OsiError("Failed to open font file: " << path);
        return false;
    }

    // Glyphs are loaded lazily, so the atlas must keep the font data alive for the lifetime of the font.
    // Ownership is transferred to the atlas, which also frees it if loading fails.
    auto fontData = IM_ALLOC(blob->size());
    memcpy(fontData, blob->data(), blob->size());

    auto& io = ImGui::GetIO();
    ImFontConfig cfg;
    cfg.SizePixels = request.SizePixels;
    strncpy_s(cfg.Name, request.Key.GetString(), request.Key.GetLength()+1);

    request.Font = io.Fonts->AddFontFromMemoryTTF(fontData, (int)blob->size(), 0.0f, &cfg);
    if (!request.Font) {
        OsiError("Failed to load font file (not a valid TTF font?): " << path);
        return false;
    }

    if (!request.MergePath.empty() && request.MergeLast >= request.MergeFirst && request.MergeLast <= 0xFFFF) {
        // A second file (an icon font, typically) whose glyphs in the given range join the font just added.
        // ImGui keeps the pointer to the range for as long as the font lives.
        static std::deque<std::array<ImWchar, 3>> mergeRanges;
        mergeRanges.push_back({ (ImWchar)request.MergeFirst, (ImWchar)request.MergeLast, 0 });

        auto mergeBlob = script::LoadExternalFile(request.MergePath, PathRootType::Data);
        if (!mergeBlob) {
            OsiError("Failed to open font file to merge: " << request.MergePath);
        } else {
            auto mergeData = IM_ALLOC(mergeBlob->size());
            memcpy(mergeData, mergeBlob->data(), mergeBlob->size());

            ImFontConfig mergeCfg;
            mergeCfg.SizePixels = request.SizePixels;
            mergeCfg.GlyphRanges = mergeRanges.back().data();
            mergeCfg.MergeMode = true;
            if (!io.Fonts->AddFontFromMemoryTTF(mergeData, (int)mergeBlob->size(), 0.0f, &mergeCfg)) {
                OsiError("Failed to merge font file (not a valid TTF font?): " << request.MergePath);
            }
        }
    }

    return true;
}

// Read the first surface of a BC7 Texture2D. The game's Noesis UI images use this format.
static std::vector<uint8_t> DecodeDds(StringView bytes, int& width, int& height)
{
    constexpr size_t headerSize = 148;
    if (bytes.size() < headerSize || bytes.substr(0, 4) != "DDS " || bytes.substr(84, 4) != "DX10") return {};
    auto read32 = [&](size_t offset) {
        uint32_t value;
        memcpy(&value, bytes.data() + offset, sizeof(value));
        return value;
    };
    auto const format = read32(128);
    auto const w = read32(16);
    auto const h = read32(12);
    if (read32(4) != 124 || read32(76) != 32 || (format != 98 && format != 99)
        || read32(132) != 3 || (read32(136) & 4) != 0 || read32(140) != 1
        || w == 0 || w > 8192 || h == 0 || h > 8192) return {};

    auto const blocksX = (w + 3) / 4;
    auto const blocksY = (h + 3) / 4;
    if (bytes.size() - headerSize < blocksX * blocksY * 16) return {};
    std::vector<uint8_t> pixels(size_t(w) * h * 4);
    for (uint32_t y = 0; y < h; y += 4) {
        for (uint32_t x = 0; x < w; x += 4) {
            auto const offset = headerSize + ((y / 4) * blocksX + (x / 4)) * 16;
            alignas(uint64_t) uint8_t compressed[16];
            memcpy(compressed, bytes.data() + offset, sizeof(compressed));
            uint8_t rgba[64];
            bcdec_bc7(compressed, rgba, 16);
            for (uint32_t row = 0; row < 4 && y + row < h; ++row) {
                auto const dest = (size_t(y + row) * w + x) * 4;
                memcpy(pixels.data() + dest, rgba + row * 16, std::min(4u, w - x) * 4);
            }
        }
    }
    width = (int)w;
    height = (int)h;
    return pixels;
}

std::tuple<int, int, STDString> IMGUIManager::DecodeArtworkThumbnail(StringView bytes, int limit)
{
    if (limit < 1 || limit > 96 || bytes.empty() || bytes.size() > 16 * 1024 * 1024) return {};
    int width = 0, height = 0;
    std::vector<uint8_t> dds;
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> decoded(nullptr, stbi_image_free);
    if (bytes.starts_with("DDS ")) {
        dds = DecodeDds(bytes, width, height);
    } else {
        auto const data = reinterpret_cast<stbi_uc const*>(bytes.data());
        auto const length = static_cast<int>(bytes.size());
        int channels;
        if (!stbi_info_from_memory(data, length, &width, &height, &channels)
            || width > 4096 || height > 4096) return {};
        decoded.reset(stbi_load_from_memory(data, length, &width, &height, &channels, 4));
    }
    auto const pixels = dds.empty() ? decoded.get() : dds.data();
    if (!pixels) return {};
    int const scale = std::max({width, height, limit});
    int const outWidth = std::max(1, width * limit / scale);
    int const outHeight = std::max(1, height * limit / scale);
    STDString result(size_t(outWidth) * outHeight * 4, '\0');
    for (int y = 0; y < outHeight; ++y) {
        for (int x = 0; x < outWidth; ++x) {
            auto const source = (size_t((2*y+1)*height/(2*outHeight)) * width + (2*x+1)*width/(2*outWidth)) * 4;
            memcpy(result.data() + (size_t(y) * outWidth + x) * 4, pixels + source, 4);
        }
    }
    return {outWidth, outHeight, std::move(result)};
}

std::optional<TextureLoadResult> IMGUIManager::RegisterFileTexture(FixedString const& path, bool fromDisk)
{
    auto loaded = fileTextures_.try_get(path);
    if (loaded) {
        loaded->RefCount++;
        loaded->ReleaseCountdown = 0;
        return loaded->LoadResult;
    }

    if (!initialized_ || !renderer_) return {};

    std::optional<STDString> blob;
    if (fromDisk) {
        // GateKit: a file anywhere on the disk, read directly. The game's file system reaches only
        // its own data; this is the extender reading a file itself.
        std::ifstream f(FromUTF8(path.GetStringView()).c_str(), std::ios::in | std::ios::binary);
        if (f.good()) {
            STDString body;
            f.seekg(0, std::ios::end);
            body.resize((unsigned)f.tellg());
            f.seekg(0, std::ios::beg);
            f.read(body.data(), body.size());
            blob = std::move(body);
        }
    } else {
        blob = script::LoadExternalFile(path.GetStringView(), PathRootType::Data);
    }

    if (!blob) {
        OsiError("Failed to open image file: " << path.GetString());
        return {};
    }

    int width{ 0 }, height{ 0 }, channels{ 0 };
    StringView bytes(blob->data(), blob->size());
    std::vector<uint8_t> dds;
    std::unique_ptr<stbi_uc, decltype(&stbi_image_free)> decoded(nullptr, stbi_image_free);
    if (bytes.starts_with("DDS ")) {
        dds = DecodeDds(bytes, width, height);
    } else {
        decoded.reset(stbi_load_from_memory((stbi_uc const*)bytes.data(), (int)bytes.size(), &width, &height, &channels, 4));
    }
    auto pixels = dds.empty() ? decoded.get() : dds.data();
    if (pixels == nullptr) {
        OsiError("Failed to decode image file (png, jpg, tga, bmp and BC7 DDS are supported): " << path.GetString());
        return {};
    }

    std::optional<TextureOpaqueHandle> handle;
    if (width > 0 && height > 0 && width <= 8192 && height <= 8192) {
        handle = renderer_->CreateTexture(pixels, (uint32_t)width, (uint32_t)height);
    }

    if (!handle) {
        OsiError("Failed to create a texture for image file (too large, or not supported by this renderer): " << path.GetString());
        return {};
    }

    FileTexture texture;
    texture.LoadResult = TextureLoadResult{ *handle, (uint32_t)width, (uint32_t)height };
    texture.RefCount = 1;
    fileTextures_.set(path, texture);
    return texture.LoadResult;
}

void IMGUIManager::UnregisterFileTexture(FixedString const& path)
{
    auto loaded = fileTextures_.try_get(path);
    if (loaded && loaded->RefCount > 0 && --loaded->RefCount == 0) {
        loaded->ReleaseCountdown = FileTextureReleaseFrames;
    }
}

void IMGUIManager::UpdateFileTextures()
{
    Array<FixedString> released;
    for (auto const& it : fileTextures_) {
        auto& texture = it.Value();
        if (texture.RefCount == 0 && texture.ReleaseCountdown > 0 && --texture.ReleaseCountdown == 0) {
            renderer_->DestroyTexture(texture.LoadResult.OpaqueHandle);
            released.push_back(it.Key());
        }
    }

    for (auto const& path : released) {
        fileTextures_.remove(path);
    }
}

Array<FixedString> IMGUIManager::GetFontNames()
{
    Array<FixedString> names;
    for (auto const& font : fonts_) {
        names.push_back(font.Key());
    }

    return names;
}

IMGUIManager::FontData* IMGUIManager::GetFont(FixedString const& name)
{
    return fonts_.try_get(name);
}

void IMGUIManager::SetScale(float scale)
{
    requestedScale_ = scale;
}

void IMGUIManager::SetUIScaleMultiplier(float scale)
{
    requestedUiScaleMultiplier_ = scale;
}

void IMGUIManager::SetFontScaleMultiplier(float scale)
{
    requestedFontScaleMultiplier_ = scale;
}

glm::ivec2 IMGUIManager::GetViewportSize()
{
    return renderer_->GetViewportSize();
}

BackendInfo IMGUIManager::GetBackendInfo()
{
    return renderer_->GetBackendInfo();
}

void IMGUIManager::SetPaperWhite(float nits)
{
    renderer_->SetPaperWhite(nits);
}

bool IMGUIManager::RequestScreenshot(StringView path, bool withOverlay)
{
    return renderer_ ? renderer_->RequestScreenshot(path, withOverlay) : false;
}

bool IMGUIManager::ScreenshotPending()
{
    return renderer_ ? renderer_->ScreenshotPending() : false;
}

bool IMGUIManager::EnableFrameMirror(bool enabled)
{
    return renderer_ ? renderer_->EnableFrameMirror(enabled) : false;
}

std::optional<FrameMirrorInfo> IMGUIManager::FrameMirrorStatus()
{
    return renderer_ ? renderer_->FrameMirrorStatus() : std::optional<FrameMirrorInfo>{};
}

void IMGUIManager::OnRenderBackendInitialized()
{
    IMGUI_DEBUG("IMGUIManager::OnRenderBackendInitialized()");
    OnViewportUpdated();
    frameNo_ = 0;

    if (!initialized_) {
        InitializeUI();
    }

    IMGUI_DEBUG("READY STATE CHECK - enableUI %d, initialized %d, objects %d, rendererInitialized %d",
        enableUI_ ? 1 : 0, initialized_ ? 1 : 0, objects_ ? 1 : 0, renderer_->IsInitialized() ? 1 : 0);
}

void IMGUIManager::OnViewportUpdated()
{
    auto viewport = renderer_->GetViewportSize();

    requestedScale_ = (float)viewport.y / 1610.0f;
}

#define DEFAULT_COLOR(name, value) style.Colors[ImGuiCol_##name] = value;

void IMGUIManager::UpdateStyle()
{
    OPTICK_EVENT();
    IMGUI_DEBUG("Recalculating IMGUI style");
    auto& style = ImGui::GetStyle();
    style = ImGuiStyle();

    style.WindowPadding = ImVec2(10.0f, 8.0f);
    style.WindowRounding = 4.0f;
    style.ChildRounding = 4.0f;
    style.PopupRounding = 2.0f;
    style.FrameRounding = 3.0f;
    style.ScrollbarSize = 20.0f;
    style.ScrollbarRounding = 9.0f;
    style.GrabMinSize = 16.0f;
    style.GrabRounding = 4.0f;
    style.TabRounding = 6.0f;
    style.TabBarBorderSize = 1.0f;
    style.SeparatorTextBorderSize = 4.0f;
    style.SeparatorTextPadding = ImVec2(5.0f, 3.f);

    auto BoxColor = ImVec4(0.18f, 0.15f, 0.15f, 0.78f);
    auto BoxHoverColor = ImVec4(0.38f, 0.26f, 0.21f, 0.78f);
    auto BoxActiveColor = ImVec4(0.32f, 0.24f, 0.16f, 0.78f);
    auto AccentColor = ImVec4(0.95f, 0.82f, 0.60f, 0.78f);

    DEFAULT_COLOR(Text, ImVec4(0.86f, 0.79f, 0.68f, 0.78f));
    DEFAULT_COLOR(TextDisabled, ImVec4(0.86f, 0.79f, 0.68f, 0.28f));
    DEFAULT_COLOR(WindowBg, ImVec4(0.07f, 0.07f, 0.07f, 0.90f));
    DEFAULT_COLOR(ChildBg, ImVec4(0.12f, 0.11f, 0.11f, 0.4f));
    DEFAULT_COLOR(PopupBg, ImVec4(0.18f, 0.15f, 0.15f, 0.90f));
    DEFAULT_COLOR(Border, ImVec4(0.24f, 0.15f, 0.08f, 0.00f));
    DEFAULT_COLOR(BorderShadow, ImVec4(0.07f, 0.07f, 0.07f, 0.78f));
    DEFAULT_COLOR(FrameBg, BoxColor);
    DEFAULT_COLOR(FrameBgHovered, BoxHoverColor);
    DEFAULT_COLOR(FrameBgActive, BoxActiveColor);
    DEFAULT_COLOR(TitleBg, ImVec4(0.07f, 0.07f, 0.07f, 1.00f));
    DEFAULT_COLOR(TitleBgActive, BoxActiveColor);
    DEFAULT_COLOR(TitleBgCollapsed, ImVec4(0.05f, 0.05f, 0.05f, 0.75f));
    DEFAULT_COLOR(MenuBarBg, ImVec4(0.07f, 0.07f, 0.07f, 0.47f));
    DEFAULT_COLOR(ScrollbarBg, BoxColor);
    DEFAULT_COLOR(ScrollbarGrab, ImVec4(0.36f, 0.30f, 0.27f, 0.76f));
    DEFAULT_COLOR(ScrollbarGrabHovered, ImVec4(0.47f, 0.35f, 0.28f, 0.86f));
    DEFAULT_COLOR(ScrollbarGrabActive, BoxActiveColor);
    DEFAULT_COLOR(CheckMark, ImVec4(0.86f, 0.79f, 0.68f, 0.78f));
    DEFAULT_COLOR(CheckboxSelectedBg, ImLerp(BoxColor, BoxHoverColor, 0.65f));
    DEFAULT_COLOR(SliderGrab, ImVec4(0.95f, 0.82f, 0.60f, 0.14f));
    DEFAULT_COLOR(SliderGrabActive, ImVec4(0.52f, 0.52f, 0.25f, 0.3f));
    DEFAULT_COLOR(Button, ImVec4(0.46f, 0.40f, 0.29f, 0.5f));
    DEFAULT_COLOR(ButtonHovered, ImVec4(0.64f, 0.40f, 0.28f, 0.5f));
    DEFAULT_COLOR(ButtonActive, ImVec4(0.60f, 0.48f, 0.29f, 0.5f));
    DEFAULT_COLOR(Header, ImVec4(0.36f, 0.30f, 0.27f, 0.76f));
    DEFAULT_COLOR(HeaderHovered, ImVec4(0.41f, 0.28f, 0.22f, 0.86f));
    DEFAULT_COLOR(HeaderActive, BoxActiveColor);
    DEFAULT_COLOR(Separator, BoxColor);
    DEFAULT_COLOR(SeparatorHovered, BoxHoverColor);
    DEFAULT_COLOR(SeparatorActive, BoxActiveColor);
    DEFAULT_COLOR(ResizeGrip, ImVec4(0.95f, 0.82f, 0.60f, 0.15f));
    DEFAULT_COLOR(ResizeGripHovered, BoxHoverColor);
    DEFAULT_COLOR(ResizeGripActive, BoxActiveColor);
    DEFAULT_COLOR(InputTextCursor, style.Colors[ImGuiCol_Text]);
    DEFAULT_COLOR(Tab, BoxColor);
    DEFAULT_COLOR(TabHovered, BoxHoverColor);
    DEFAULT_COLOR(TabSelected, BoxActiveColor);
    DEFAULT_COLOR(TabSelectedOverline, AccentColor);
    DEFAULT_COLOR(TabDimmed, ImVec4(0.05f, 0.05f, 0.05f, 0.78f));
    DEFAULT_COLOR(TabDimmedSelected, ImVec4(0.05f, 0.05f, 0.05f, 0.78f));
    DEFAULT_COLOR(TabDimmedSelectedOverline, ImVec4(0.00f, 0.00f, 0.00f, 0.00f));
    DEFAULT_COLOR(PlotLines, ImVec4(0.86f, 0.79f, 0.68f, 0.63f));
    DEFAULT_COLOR(PlotLinesHovered, ImVec4(0.41f, 0.28f, 0.22f, 1.00f));
    DEFAULT_COLOR(PlotHistogram, ImVec4(0.86f, 0.79f, 0.68f, 0.63f));
    DEFAULT_COLOR(PlotHistogramHovered, ImVec4(0.41f, 0.28f, 0.22f, 1.00f));
    DEFAULT_COLOR(TableHeaderBg, ImVec4(0.72f, 0.62f, 0.43f, 0.47f));
    DEFAULT_COLOR(TableBorderStrong, ImVec4(0.66f, 0.37f, 0.09f, 0.78f));
    DEFAULT_COLOR(TableBorderLight, ImVec4(0.56f, 0.46f, 0.26f, 0.78f));
    DEFAULT_COLOR(TableRowBg, ImVec4(0.63f, 0.69f, 0.34f, 0.43f));
    DEFAULT_COLOR(TableRowBgAlt, ImVec4(0.52f, 0.29f, 0.15f, 0.43f));
    DEFAULT_COLOR(TextLink, AccentColor);
    DEFAULT_COLOR(TextSelectedBg, ImVec4(0.57f, 0.21f, 0.21f, 0.43f));
    DEFAULT_COLOR(TreeLines, style.Colors[ImGuiCol_Separator]);
    DEFAULT_COLOR(DragDropTarget, ImVec4(0.6f, 0.45f, 0.3f, 1.0f));
    DEFAULT_COLOR(DragDropTargetBg, ImVec4(0.00f, 0.00f, 0.00f, 0.00f));
    DEFAULT_COLOR(UnsavedMarker, style.Colors[ImGuiCol_Text]);
    DEFAULT_COLOR(NavCursor, ImVec4(0.55f, 0.00f, 0.00f, 0.78f));
    DEFAULT_COLOR(NavWindowingHighlight, ImVec4(0.55f, 0.00f, 0.00f, 0.78f));
    DEFAULT_COLOR(NavWindowingDimBg, ImVec4(0.07f, 0.07f, 0.07f, 0.78f));
    DEFAULT_COLOR(ModalWindowDimBg, ImVec4(0.18f, 0.15f, 0.15f, 0.73f));

    auto unscaledStyle = style;
    style.ScaleAllSizes(requestedScale_ * requestedUiScaleMultiplier_);

    // IMGUI VANILLA BUG WORKAROUND - REMOVE WHEN ITS FIXED!
    // ScaleAllSizes() truncates every value (including borders), so 1px borders disappear when scaling below 1.0
    for (auto size : { &ImGuiStyle::WindowBorderSize, &ImGuiStyle::ChildBorderSize, &ImGuiStyle::PopupBorderSize,
        &ImGuiStyle::FrameBorderSize, &ImGuiStyle::ImageBorderSize, &ImGuiStyle::TabBorderSize, &ImGuiStyle::TabBarBorderSize,
        &ImGuiStyle::TabBarOverlineSize, &ImGuiStyle::TreeLinesSize, &ImGuiStyle::DragDropTargetBorderSize,
        &ImGuiStyle::InputTextCursorSize, &ImGuiStyle::SeparatorSize, &ImGuiStyle::SeparatorTextBorderSize }) {
        if (unscaledStyle.*size > 0.0f) {
            style.*size = std::max(style.*size, 1.0f);
        }
    }

    style.FontScaleMain = requestedScale_ * requestedFontScaleMultiplier_;
    scale_ = requestedScale_;
    uiScaleMultiplier_ = requestedUiScaleMultiplier_;
    fontScaleMultiplier_ = requestedFontScaleMultiplier_;
}

static void ForwardOverflowWheel(ImVec2 deferredWheel)
{
    auto& context = *GImGui;
    auto child = context.WheelingWindow;
    if (!child || context.WheelingWindowScrolledFrame != context.FrameCount
        || child->StateStorage.GetInt(OverflowWheelMarker(), -1) != context.FrameCount - 1) return;

    auto const& io = context.IO;
    ImVec2 wheel{
        ImGui::TestKeyOwner(ImGuiKey_MouseWheelX, ImGuiKeyOwner_NoOwner) ? io.MouseWheelH : 0.0f,
        ImGui::TestKeyOwner(ImGuiKey_MouseWheelY, ImGuiKeyOwner_NoOwner) ? io.MouseWheel : 0.0f
    };
    if (io.MouseWheelRequestAxisSwap) wheel = ImVec2(wheel.y, 0.0f);
    wheel.x += deferredWheel.x;
    wheel.y += deferredWheel.y;
    bool const scrollX = wheel.x != 0.0f && child->ScrollMax.x > 0.0f;
    bool const scrollY = wheel.y != 0.0f && child->ScrollMax.y > 0.0f;
    if (!scrollX && !scrollY) return;
    auto const axis = scrollX && (!scrollY || context.WheelingAxisAvg.x > context.WheelingAxisAvg.y)
        ? ImGuiAxis_X : ImGuiAxis_Y;
    auto const target = child->ScrollTarget[axis];
    if (target == FLT_MAX) return;
    // NewFrame recorded the native wheel target. Forward only the part outside the child's
    // bounds and retain its wheel lock so reversing direction scrolls the child immediately.
    auto remaining = target - ImClamp(target, 0.0f, child->ScrollMax[axis]);
    for (auto parent = child->ParentWindow; parent && remaining != 0.0f; parent = parent->ParentWindow) {
        if (!parent->Collapsed && !(parent->Flags & (ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoMouseInputs))
            && parent->ScrollMax[axis] > 0.0f) {
            auto const offset = parent->Scroll[axis];
            auto const destination = ImClamp(offset + remaining, 0.0f, parent->ScrollMax[axis]);
            if (destination != offset) {
                if (axis == ImGuiAxis_X) ImGui::SetScrollX(parent, destination);
                else ImGui::SetScrollY(parent, destination);
                remaining -= destination - offset;
            }
        }
        if (!(parent->Flags & ImGuiWindowFlags_ChildWindow)) break;
    }
}

void IMGUIManager::Update()
{
    if (!enableUI_
        || !initialized_
        || !objects_
        || !renderer_->IsInitialized()) {

        IMGUI_FRAME_DEBUG("Skip drawing - enableUI %d, initialized %d, objects %d, rendererInitialized %d",
            enableUI_ ? 1 : 0, initialized_ ? 1 : 0, objects_ ? 1 : 0, renderer_->IsInitialized() ? 1 : 0);
        frameNo_++;
        return;
    }

    OPTICK_EVENT("IMGUI Update");
    if (scale_ != requestedScale_ 
        || uiScaleMultiplier_ != requestedUiScaleMultiplier_
        || fontScaleMultiplier_ != requestedFontScaleMultiplier_) {
        UpdateStyle();
    }

    {
        OPTICK_EVENT("SDL New Frame", Optick::Category::Rendering);
        std::lock_guard _(sdl_.GetSDLMutex());
        sdl_.NewFrame();
    }

    auto defaultFont = GetFont(GFS.strMedium);
    if (defaultFont != nullptr && defaultFont->Font != nullptr) {
        ImGui::GetIO().FontDefault = defaultFont->Font;
        // Font may be shared with other sizes, so its LegacySize isn't necessarily the size we want
        ImGui::GetStyle().FontSizeBase = defaultFont->SizePixels;
    }

    if (frameNo_ == 0) {
        IMGUI_DEBUG("Draw initial frame");
    }

    frameNo_++;

    textureLoader_.Update();
    UpdateFileTextures();
    renderer_->NewFrame();
    auto const deferredWheel = GImGui->WheelingWindowWheelRemainder;
    ImGui::NewFrame();
    ForwardOverflowWheel(deferredWheel);

    DrawingContext dc{
        .UIScale = scale_
    };
    objects_->Render(dc);
    se_assert(dc.ScalingStack.empty());

    if (GetStaticSymbols().GetClientState() == ecl::GameState::Menu) {
        constexpr std::string_view version = RES_DLL_VERSION_STRING;
        constexpr auto revision = version.find('.', version.find('.') + 1);
        static auto const label = std::string("GateKit Script Extender v") + std::string(version.substr(0, revision));
        auto const brand = GetFont(FixedString("GateKitBrand"));
        auto const viewport = ImGui::GetMainViewport();
        auto const fontSize = ImClamp(viewport->Size.y * 0.024f, 20.0f, 50.0f);
        auto const font = brand ? brand->Font : ImGui::GetFont();
        auto const pos = ImVec2(viewport->Pos.x + viewport->Size.x * 0.018f,
            viewport->Pos.y + viewport->Size.y * 0.983f - fontSize);
        auto const draws = ImGui::GetForegroundDrawList();
        auto const gold = IM_COL32(235, 190, 86, 255);
        draws->AddText(font, fontSize, ImVec2(pos.x + 1.0f, pos.y + 1.0f), IM_COL32(20, 13, 7, 255), label.c_str());
        draws->AddText(font, fontSize, pos, gold, label.c_str());
    }

    {
        OPTICK_EVENT("IMGUI Render", Optick::Category::Rendering);
        ImGui::Render();
    }

    renderer_->FinishFrame();

    objects_->ClientUpdate();
}

void IMGUITextureLoader::BindRenderer(RenderingBackend* renderer)
{
    renderer_ = renderer;
}

void IMGUITextureLoader::Update()
{
    Array<FixedString> unloaded;
    for (auto const& it : pendingUnloads_) {
        if (--it.Value().WaitForFrames == 0) {
            renderer_->UnregisterTexture(it.Value().Id);

            auto textureManager = (*GetStaticSymbols().ls__gGlobalResourceManager)->TextureManager;
            (*GetStaticSymbols().ls__TextureManager__UnloadTexture)(textureManager, it.Key());

            unloaded.push_back(it.Key());
        }
    }

    for (auto const& tex : unloaded) {
        pendingUnloads_.remove(tex);
    }
}

std::optional<TextureLoadResult> IMGUITextureLoader::IncTextureRef(FixedString const& textureGuid)
{
    if (!renderer_) {
        ERR("Loading texture with no rendering backend?");
        return {};
    }

    auto refs = refCounts_.try_get(textureGuid);
    if (refs) {
        refs->RefCount++;
        return refs->LoadResult;
    }

    auto tex = (resource::TextureResource*)GetStaticSymbols().GetCurrentResourceBank()->GetResource(ResourceBankType::Texture, textureGuid);
    if (!tex) {
        return {};
    }
    
    if (tex->Type != TextureType::T1D // shouldn't be here, but tex type is set incorrectly for some atlases
        && tex->Type != TextureType::T2D) {
        ERR("Cannot render texture '%s': expected 2D texture, got %d", textureGuid.GetString(), tex->Type);
        return {};
    }

    auto descriptor = (*GetStaticSymbols().ls__AppliedMaterial__LoadTexture)(nullptr, textureGuid);
    if (!descriptor) {
        return {};
    }

    auto loadResult = renderer_->RegisterTexture(descriptor);
    if (!loadResult) {
        auto textureManager = (*GetStaticSymbols().ls__gGlobalResourceManager)->TextureManager;
        (*GetStaticSymbols().ls__TextureManager__UnloadTexture)(textureManager, textureGuid);
        return {};
    }

    refCounts_.set(textureGuid, TextureRefCount{ descriptor, *loadResult, 1 });
    pendingUnloads_.remove(textureGuid);
    return *loadResult;
}


bool IMGUITextureLoader::DecTextureRef(TextureOpaqueHandle id, FixedString const& textureGuid)
{
    if (!renderer_) {
        ERR("Unloading texture with no rendering backend?");
        return false;
    }

    auto refs = refCounts_.try_get(textureGuid);
    if (!refs) {
        ERR("Trying to release reference to texture '%s' but it has no references?", textureGuid.GetString());
        return false;
    }
    
    if (--refs->RefCount == 0) {
        refCounts_.remove(textureGuid);
        pendingUnloads_.set(textureGuid, TextureUnloadRequest{ id, DeleteAfterFrames });
    }

    return true;
}

std::optional<TextureLoadResult> IMGUIManager::RegisterTexture(FixedString const& textureGuid)
{
    return textureLoader_.IncTextureRef(textureGuid);
}

void IMGUIManager::UnregisterTexture(TextureOpaqueHandle id, FixedString const& textureGuid)
{
    textureLoader_.DecTextureRef(id, textureGuid);
}

std::optional<ImTextureID> IMGUIManager::BindTexture(TextureOpaqueHandle opaqueHandle)
{
    return renderer_->BindTexture(opaqueHandle);
}

END_NS()
