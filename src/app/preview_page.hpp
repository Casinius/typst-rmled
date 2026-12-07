#pragma once

#include <RmlUi/Core/CallbackTexture.h>
#include <RmlUi/Core/Element.h>
#include <RmlUi/Core/Geometry.h>
#include <typstdriver/engine.hpp>

namespace studio {

// Construct, update, render, and destroy on the RmlUi main thread.
class PreviewPage : public Rml::Element {
public:
    RMLUI_RTTI_DeclareWithParent(PreviewPage, Rml::Element)

    explicit PreviewPage(const Rml::String& tag);

    // Takes ownership of tightly packed, premultiplied RGBA8 pixels. Page
    // dimensions are Typst points; zoom controls layout, not texture resolution.
    void setPage(typstdriver::Image image, double widthPoints, double heightPoints, double zoom);

protected:
    void OnRender() override;
    void OnResize() override;
    void OnPropertyChange(const Rml::PropertyIdSet& changedProperties) override;

private:
    Rml::CallbackTextureSource textureSource_;
    Rml::Geometry geometry_;
    bool hasImage_ = false;
    bool geometryDirty_ = true;
};

// Call on the main thread after Rml::Initialise(), before loading documents.
// The instancer remains alive through Rml::Shutdown().
void registerPreviewPage();

} // namespace studio
