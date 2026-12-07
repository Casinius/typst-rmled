#include "preview_page.hpp"

#include <RmlUi/Core/ComputedValues.h>
#include <RmlUi/Core/ElementInstancer.h>
#include <RmlUi/Core/Factory.h>
#include <RmlUi/Core/MeshUtilities.h>
#include <RmlUi/Core/Property.h>
#include <RmlUi/Core/PropertyIdSet.h>
#include <RmlUi/Core/RenderManager.h>

#include <cmath>
#include <limits>
#include <memory>
#include <utility>

namespace studio {

RMLUI_RTTI_Define(PreviewPage)

PreviewPage::PreviewPage(const Rml::String& tag) : Rml::Element(tag) {}

void PreviewPage::setPage(typstdriver::Image image, double widthPoints, double heightPoints, double zoom)
{
    const auto layoutDimension = [zoom](double points) -> float {
        const double dimension = points * zoom;
        return std::isfinite(dimension) && dimension > 0 && dimension <= std::numeric_limits<float>::max()
            ? static_cast<float>(dimension)
            : 0.0f;
    };
    SetProperty(Rml::PropertyId::Width, Rml::Property(layoutDimension(widthPoints), Rml::Unit::DP));
    SetProperty(Rml::PropertyId::Height, Rml::Property(layoutDimension(heightPoints), Rml::Unit::DP));

    textureSource_ = {};
    hasImage_ = false;
    geometryDirty_ = true;

    // Check the span before handing it to the renderer, including overflow and
    // the signed dimensions required by RmlUi. An empty image clears the page.
    if (image.width == 0 || image.height == 0 || image.width > std::numeric_limits<int>::max()
        || image.height > std::numeric_limits<int>::max()
        || image.width > std::numeric_limits<std::size_t>::max() / 4 / image.height)
        return;
    const std::size_t byteCount = std::size_t(image.width) * image.height * 4;
    if (image.pixels.size() != byteCount)
        return;

    // RenderManager copies the callback and may invoke it again after releasing
    // textures. Keep the pixels alive independently of this element and caller.
    auto ownedImage = std::make_shared<const typstdriver::Image>(std::move(image));
    textureSource_ = Rml::CallbackTextureSource(
        [ownedImage](const Rml::CallbackTextureInterface& textureInterface) {
            return textureInterface.GenerateTexture(
                {ownedImage->pixels.data(), ownedImage->pixels.size()},
                {static_cast<int>(ownedImage->width), static_cast<int>(ownedImage->height)});
        });
    hasImage_ = true;
}

void PreviewPage::OnRender()
{
    auto* renderManager = GetRenderManager();
    if (!hasImage_ || !renderManager)
        return;

    const Rml::Vector2f dimensions = GetBox().GetSize(Rml::BoxArea::Content);
    if (dimensions.x <= 0 || dimensions.y <= 0)
        return;

    if (geometryDirty_) {
        const auto& computed = GetComputedValues();
        const auto color = computed.image_color().ToPremultiplied(computed.opacity());
        Rml::Mesh mesh = geometry_.Release(Rml::Geometry::ReleaseMode::ClearMesh);
        Rml::MeshUtilities::GenerateQuad(mesh, Rml::Vector2f(0), dimensions, color, Rml::Vector2f(0), Rml::Vector2f(1));
        geometry_ = renderManager->MakeGeometry(std::move(mesh));
        geometryDirty_ = false;
    }

    geometry_.Render(GetAbsoluteOffset(Rml::BoxArea::Content), textureSource_.GetTexture(*renderManager));
}

void PreviewPage::OnResize()
{
    Rml::Element::OnResize();
    geometryDirty_ = true;
}

void PreviewPage::OnPropertyChange(const Rml::PropertyIdSet& changedProperties)
{
    Rml::Element::OnPropertyChange(changedProperties);
    if (changedProperties.Contains(Rml::PropertyId::ImageColor) || changedProperties.Contains(Rml::PropertyId::Opacity))
        geometryDirty_ = true;
}

void registerPreviewPage()
{
    static Rml::ElementInstancerGeneric<PreviewPage> instancer;
    Rml::Factory::RegisterElementInstancer("preview-page", &instancer);
}

} // namespace studio
