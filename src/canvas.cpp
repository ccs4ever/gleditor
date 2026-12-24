/**
 * @file canvas.cpp
 * @brief Implementation of the rectangle-and-text drawing surface.
 */
#include <gleditor/canvas.hpp> // IWYU pragma: associated
#include <gleditor/logging.hpp>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <gleditor/doc.hpp>
#include <gleditor/glyphcache/cache.hpp>
#include <gleditor/image_cache.hpp>
#include <gleditor/paths.hpp>
#include <gleditor/render/device.hpp>
#include <gleditor/render/shader_source.hpp>
#include <gleditor/render_state.hpp>
#include <gleditor/text/font.hpp>
#include <gleditor/text/layout.hpp>
#include <glm/gtc/type_ptr.hpp>

namespace {

void validateRect(const gleditor::ui::Rect &box) {
  if (!std::isfinite(box.left) || !std::isfinite(box.bottom) ||
      !std::isfinite(box.width) || !std::isfinite(box.height) ||
      !std::isfinite(box.left + box.width) ||
      !std::isfinite(box.bottom + box.height) || box.width < 0.0F ||
      box.height < 0.0F) {
    throw std::invalid_argument(
        "Canvas rectangle must have finite nonnegative extents");
  }
}

gleditor::ui::Rect intersect(const gleditor::ui::Rect &a,
                             const gleditor::ui::Rect &b) {
  const float left   = std::max(a.left, b.left);
  const float bottom = std::max(a.bottom, b.bottom);
  return {
      .left   = left,
      .bottom = bottom,
      .width =
          std::max(0.0F, std::min(a.left + a.width, b.left + b.width) - left),
      .height = std::max(
          0.0F, std::min(a.bottom + a.height, b.bottom + b.height) - bottom)};
}

struct ScopedClip {
  gleditor::Canvas &canvas;
  ScopedClip(gleditor::Canvas &canvas, const gleditor::ui::Rect &box)
      : canvas(canvas) {
    canvas.pushClip(box);
  }
  ~ScopedClip() { canvas.popClip(); }
};

/// Copy a matrix into the flat array the device uniform structs carry.
std::array<float, 16> toArray(const glm::mat4 &mat) {
  std::array<float, 16> out{};
  const auto *src = glm::value_ptr(mat);
  std::copy_n(src, out.size(), out.begin());
  return out;
}

/**
 * @brief One instance of the image pipeline, matching image.vert.glsl.
 *
 * Unlike Doc::VBORow this is not bit-packed: a page holds dozens of images at
 * most, not a million glyphs, so there is nothing to gain from squeezing it
 * and clarity is worth more. Field order and offsets must stay in step with
 * imageLayout() and with the attribute locations in
 * assets/shaders/image.vert.glsl.
 */
struct ImageRow {
  std::array<float, 2> pos{};  ///< Centre of the quad, model space.
  std::array<float, 2> size{}; ///< Width, height, in layout pixels.
  std::array<float, 4> uv{};   ///< u0, v0 (bottom left), u1, v1 (top right).
  std::uint32_t layer{};
  std::uint32_t tint{}; ///< Packed RGBA8.
  /// Picking index; the kind half of the tag is hardcoded in the vertex
  /// stage, since every quad this pipeline draws is an image.
  std::uint32_t index{};
};

render::VertexLayout imageLayout() {
  using render::AttributeType;
  static_assert(sizeof(ImageRow) == 44,
                "read by a shader that names its fields by offset; padding "
                "it would silently shift every attribute");

  render::VertexLayout out;
  out.stride     = sizeof(ImageRow);
  out.attributes = {
      {.name       = "imgPos",
       .location   = 0,
       .type       = AttributeType::Float,
       .components = 2,
       .offset     = offsetof(ImageRow, pos)},
      {.name       = "imgSize",
       .location   = 1,
       .type       = AttributeType::Float,
       .components = 2,
       .offset     = offsetof(ImageRow, size)},
      {.name       = "imgUv",
       .location   = 2,
       .type       = AttributeType::Float,
       .components = 4,
       .offset     = offsetof(ImageRow, uv)},
      {.name       = "imgLayer",
       .location   = 3,
       .type       = AttributeType::UnsignedInt,
       .components = 1,
       .offset     = offsetof(ImageRow, layer)},
      {.name       = "imgTint",
       .location   = 4,
       .type       = AttributeType::UnsignedInt,
       .components = 1,
       .offset     = offsetof(ImageRow, tint)},
      {.name       = "imgIndex",
       .location   = 5,
       .type       = AttributeType::UnsignedInt,
       .components = 1,
       .offset     = offsetof(ImageRow, index)},
  };
  return out;
}

} // namespace

namespace gleditor {

Canvas::Canvas(render::RenderDevice *const aDevice, std::string aFontName,
               const std::uint32_t initialRows)
    : device(aDevice), fontName(std::move(aFontName)),
      pool(std::make_unique<BufferPool>(aDevice, sizeof(Doc::VBORow),
                                        initialRows)),

      imagePool(std::make_unique<BufferPool>(aDevice, sizeof(ImageRow),
                                             initialRows / 16)) {}

Canvas::~Canvas() = default;

void Canvas::createPipeline(const render::PipelineDesc &documentDesc,
                            const bool depthTest) {
  render::PipelineDesc desc = documentDesc;
  desc.name                 = "canvas";
  desc.depthTest            = depthTest;
  pipeline                  = device->createPipeline(desc);

  const auto shaders = assetPath("shaders");
  render::PipelineDesc imageDesc;
  imageDesc.name         = "canvas-image";
  imageDesc.shaderName   = "image";
  imageDesc.vertexSource = render::readShaderBody(shaders + "/image.vert.glsl");
  imageDesc.fragmentSource =
      render::readShaderBody(shaders + "/image.frag.glsl");
  imageDesc.spirvDir  = documentDesc.spirvDir;
  imageDesc.layout    = imageLayout();
  imageDesc.depthTest = depthTest;
  imagePipeline       = device->createPipeline(imageDesc);
}

void Canvas::clear() {
  textBounds.reset();
  clips.clear();
  rows.clear();
  pendingInstances = 0;
  imageRows.clear();
  pendingImageInstances = 0;
}

void Canvas::pushClip(const ui::Rect box) {
  validateRect(box);
  clips.push_back(clips.empty() ? box : intersect(clips.back(), box));
}

void Canvas::popClip() {
  if (clips.empty()) {
    throw std::logic_error("Canvas clip stack is empty");
  }
  clips.pop_back();
}

void Canvas::setTag(const std::uint32_t kind, const std::uint32_t index) {
  tagKind  = kind;
  tagIndex = index;
}

void Canvas::setIdentity(const std::uint32_t docIndex,
                         const std::uint32_t pageIndex) {
  identity = render::packTagIdentity(0, docIndex, pageIndex);
}

void Canvas::pushQuad(float centreX, float centreY, float width, float height,
                      const std::uint32_t foreground,
                      const std::uint32_t background, const std::uint32_t layer,
                      float texX, float texY, const bool solid) {
  // The width and height fields the vertex stage unpacks are 12 bits each, so
  // a quad larger than this cannot be described. Clamping rather than asserting
  // because the sizes come from whatever a caller is drawing, and a panel too
  // big is a visual mistake where a failed assertion is a crash.
  const auto clamp = [](const float value) {
    return static_cast<unsigned int>(std::clamp(
        value, 0.0F, static_cast<float>(Doc::VBORow::maxQuadExtent)));
  };

  if (!std::isfinite(centreX) || !std::isfinite(centreY) ||
      !std::isfinite(width) || !std::isfinite(height)) {
    return;
  }
  if (!clips.empty()) {
    const float packedWidth  = static_cast<float>(clamp(width));
    const float packedHeight = static_cast<float>(clamp(height));
    const ui::Rect original{centreX - packedWidth * 0.5F,
                            centreY - packedHeight * 0.5F, packedWidth,
                            packedHeight};
    const auto cropped = intersect(original, clips.back());
    if (cropped.width <= 0.0F || cropped.height <= 0.0F) {
      return;
    }
    float left   = cropped.left;
    float bottom = cropped.bottom;
    width        = cropped.width;
    height       = cropped.height;
    if (!solid) {
      // The glyph format names integer atlas origins and extents. Crop whole
      // texels inward so fractional clip edges cannot shift glyph sampling.
      const float dx = std::ceil(left - original.left);
      const float dy = std::ceil(bottom - original.bottom);
      width = std::floor(cropped.left + cropped.width - original.left) - dx;
      height =
          std::floor(cropped.bottom + cropped.height - original.bottom) - dy;
      left   = original.left + dx;
      bottom = original.bottom + dy;
      texX += dx;
      texY += dy;
    }
    width  = static_cast<float>(clamp(width));
    height = static_cast<float>(clamp(height));
    if (width <= 0.0F || height <= 0.0F) {
      return;
    }
    centreX = left + width * 0.5F;
    centreY = bottom + height * 0.5F;
  }

  const Doc::VBORow row{
      .pos        = {centreX, centreY},
      .foreground = Doc::VBORow::ink(foreground, Doc::VBORow::onPaper, solid),
      .atlas      = Doc::VBORow::atlasAt(static_cast<unsigned int>(texX),
                                         static_cast<unsigned int>(texY)),
      .quad  = Doc::VBORow::box(static_cast<unsigned char>(layer), clamp(width),
                                clamp(height), tagKind),
      .paper = Doc::VBORow::paperAt(background, tagIndex)};

  const auto *const bytes = reinterpret_cast<const std::byte *>(&row);
  rows.insert(rows.end(), bytes, bytes + sizeof(row));
  pendingInstances++;
}

void Canvas::addRect(const float left, const float bottom, const float width,
                     const float height, const std::uint32_t colour) {
  if (width <= 0.0F || height <= 0.0F) {
    return;
  }
  // Solid, so the fragment stage fills it with this colour and never samples
  // the atlas.
  pushQuad(left + (width / 2.0F), bottom + (height / 2.0F), width, height,
           colour, colour, 0, 0.0F, 0.0F, true);
}

void Canvas::addRoundedRect(const float left, const float bottom,
                            const float width, const float height,
                            const float radius, const std::uint32_t colour) {
  if (width <= 0.0F || height <= 0.0F) {
    return;
  }
  const float r = std::min(radius, std::min(width * 0.5F, height * 0.5F));
  if (r <= 0.5F) {
    addRect(left, bottom, width, height, colour);
    return;
  }
  // Central column
  addRect(left + r, bottom, width - 2.0F * r, height, colour);
  // Left and right side strips
  addRect(left, bottom + r, r, height - 2.0F * r, colour);
  addRect(left + width - r, bottom + r, r, height - 2.0F * r, colour);
  // Corner stepped quads approximating the quarter circle arc
  const int steps   = std::max(2, static_cast<int>(std::ceil(r)));
  const float stepH = r / static_cast<float>(steps);
  for (int i = 0; i < steps; ++i) {
    const float y0   = static_cast<float>(i) * stepH;
    const float yMid = y0 + stepH * 0.5F;
    const float dy   = r - yMid;
    const float dx   = r - std::sqrt(std::max(0.0F, r * r - dy * dy));
    const float w    = r - dx;
    if (w <= 0.0F) continue;
    // Bottom-left corner
    addRect(left + dx, bottom + y0, w, stepH, colour);
    // Bottom-right corner
    addRect(left + width - r, bottom + y0, w, stepH, colour);
    // Top-left corner
    addRect(left + dx, bottom + height - y0 - stepH, w, stepH, colour);
    // Top-right corner
    addRect(left + width - r, bottom + height - y0 - stepH, w, stepH, colour);
  }
}

void Canvas::addLine(const float fromX, const float fromY, const float toX,
                     const float toY, const float thickness,
                     const std::uint32_t colour) {
  // A horizontal or vertical line's shared coordinate is meant to land as a
  // crisp band of `thickness` device pixels, both of whose edges (centre +/-
  // thickness/2) fall on exact pixel boundaries. Left as given, a
  // caller-computed value that happens to put one edge on a boundary but not
  // the other (as height - barHeight and similar UI layout arithmetic
  // routinely produce -- an exact-integer centre with odd/whole thickness is
  // the common case) makes the band straddle an extra row/column half in
  // each -- an ambiguous split that different rasterisers (or even the same
  // one under different multisample settings) are free to resolve
  // differently, which is what made compare-backends.sh's opengl-vs-vulkan
  // frames disagree on UI chrome despite drawing pixel-identical document
  // content. Snapping the low edge to the nearest integer removes the
  // ambiguity at the source, for any whole or half-integer thickness (1px,
  // 1.5px, 2px, ...): the band then lands unambiguously on every backend,
  // nudged by less than a pixel from what the caller asked for. Only
  // axis-aligned segments are snapped -- radial_menu's angled borders have
  // extent on both axes and are left exactly as given, since "nearest pixel
  // boundary" has no well-defined meaning for a diagonal line.
  auto snappedFromX         = fromX;
  auto snappedFromY         = fromY;
  auto snappedToX           = toX;
  auto snappedToY           = toY;
  const float halfThickness = thickness * 0.5F;
  if (fromY == toY) {
    snappedFromY = snappedToY =
        std::round(fromY - halfThickness) + halfThickness;
  } else if (fromX == toX) {
    snappedFromX = snappedToX =
        std::round(fromX - halfThickness) + halfThickness;
  }

  const auto minX  = std::min(snappedFromX, snappedToX);
  const auto minY  = std::min(snappedFromY, snappedToY);
  const auto spanX = std::abs(snappedToX - snappedFromX);
  const auto spanY = std::abs(snappedToY - snappedFromY);
  // A segment with no extent in one axis is exactly a thin rectangle; one with
  // extent in both is covered by its bounding box, which is the closest an
  // axis-aligned quad gets.
  addRect(minX - (thickness / 2.0F), minY - (thickness / 2.0F),
          std::max(spanX, thickness), std::max(spanY, thickness), colour);
}

void Canvas::pushImageRow(float left, float bottom, float width, float height,
                          const int layer, float u0, float v0, float u1,
                          float v1, const std::uint32_t tint) {
  if (!clips.empty()) {
    const auto cropped = intersect({left, bottom, width, height}, clips.back());
    if (cropped.width <= 0.0F || cropped.height <= 0.0F) {
      return;
    }
    const float du     = (u1 - u0) / width;
    const float dv     = (v1 - v0) / height;
    const float startU = u0 + (cropped.left - left) * du;
    const float startV = v0 + (cropped.bottom - bottom) * dv;
    u0                 = startU;
    v0                 = startV;
    u1                 = startU + cropped.width * du;
    v1                 = startV + cropped.height * dv;
    left               = cropped.left;
    bottom             = cropped.bottom;
    width              = cropped.width;
    height             = cropped.height;
  }
  const ImageRow row{.pos   = {left + (width / 2.0F), bottom + (height / 2.0F)},
                     .size  = {width, height},
                     .uv    = {u0, v0, u1, v1},
                     .layer = static_cast<std::uint32_t>(layer),
                     .tint  = tint,
                     .index = tagIndex};

  const auto *const bytes = reinterpret_cast<const std::byte *>(&row);
  imageRows.insert(imageRows.end(), bytes, bytes + sizeof(row));
  pendingImageInstances++;
}

void Canvas::addImage(const float left, const float bottom, const float width,
                      const float height, const ImageResource &image,
                      const std::uint32_t tint) {
  if (width <= 0.0F || height <= 0.0F || !image.valid()) {
    return;
  }
  imageAtlas = image.texture;
  pushImageRow(left, bottom, width, height, *image.layer, image.u0, image.v0,
               image.u1, image.v1, tint);
}

TextMetrics Canvas::measureText(const std::string_view utf8) const {
  auto font = text::FontManager::instance().getFont(fontName);
  text::LayoutOptions opts{
      .maxWidthPx      = std::nullopt,
      .maxHeightPx     = std::nullopt,
      .singleParagraph = true,
      .ellipsize       = false,
  };
  auto shaping = text::TextLayout::layoutSingleLine(utf8, font, opts);
  return {.width  = static_cast<float>(shaping.textWidthPx),
          .height = static_cast<float>(shaping.textHeightPx)};
}

TextMetrics
Canvas::addText(RenderState &state, const float left, const float top,
                const std::string_view utf8, const std::uint32_t colour,
                const std::uint32_t background,
                const std::span<const DecoratedRange> decoratedRanges) {
  auto font = text::FontManager::instance().getFont(fontName);
  if (!font) {
    return {};
  }

  text::LayoutOptions opts{
      .maxWidthPx      = std::nullopt,
      .maxHeightPx     = std::nullopt,
      .singleParagraph = true,
      .ellipsize       = false,
      .decoratedRanges = std::vector<DecoratedRange>(decoratedRanges.begin(),
                                                     decoratedRanges.end()),
  };
  auto shaping = text::TextLayout::layoutSingleLine(utf8, font, opts);
  if (shaping.textWidthPx <= 0 || shaping.textHeightPx <= 0) {
    return {};
  }

  static const auto layoutLogger = logging::category("ui.layout");
  if (textBounds && layoutLogger->should_log(spdlog::level::debug)) {
    ui::reportTextOverflow(
        {.left   = left,
         .bottom = top - static_cast<float>(shaping.textHeightPx),
         .width  = static_cast<float>(shaping.textWidthPx),
         .height = static_cast<float>(shaping.textHeightPx)},
        *textBounds, tagKind, tagIndex);
  }

  drawText(state, left, top, shaping, colour, background);

  return {.width  = static_cast<float>(shaping.textWidthPx),
          .height = static_cast<float>(shaping.textHeightPx)};
}

void Canvas::drawText(RenderState &state, const float left, const float top,
                      const PageShaping &shaping, const std::uint32_t colour,
                      const std::uint32_t background) {
  const auto font = text::FontManager::instance().getFont(fontName);
  for (const auto &g : shaping.glyphs) {
    const auto glyphPlaced = state.glyphCache.put(
        g.chr, font, gleditor::decorationSetFor(g.decorations));
    if (!glyphPlaced) {
      // One glyph the atlas cannot take is one glyph not drawn; the rest of
      // the label still is.
      GLEDITOR_LOG_DEBUG("render.glyphs", "skipping a glyph: {}",
                         toString(glyphPlaced.error()));
      continue;
    }
    const auto &glyph = *glyphPlaced;
    const auto width  = static_cast<float>(static_cast<int>(glyph.dims.width));
    const auto height = static_cast<float>(static_cast<int>(glyph.dims.height));
    if (0.0F == width || 0.0F == height) {
      continue;
    }

    const auto glyphLeft = left + g.clusterLeft;
    const auto glyphTop  = top - g.clusterTop;

    pushQuad(glyphLeft + (width / 2.0F), glyphTop - (height / 2.0F), width,
             height, colour, background,
             static_cast<std::uint32_t>(glyph.layer), glyph.texCoords.topLeft.x,
             glyph.texCoords.topLeft.y, false);
  }
}

BoxedText
Canvas::addText(RenderState &state, const ui::Rect box,
                const std::string_view utf8, const std::uint32_t colour,
                const std::uint32_t background,
                const text::TextFit &constraints, text::ShapingCache *cache,
                const std::span<const DecoratedRange> decoratedRanges) {
  validateRect(box);
  BoxedText result{.box = box};
  if (box.width == 0.0F || box.height == 0.0F) {
    result.fitted.truncated = !utf8.empty();
    return result;
  }
  auto fitConstraints       = constraints;
  fitConstraints.maxWidthPx = constraints.maxWidthPx
                                  ? std::min(box.width, *constraints.maxWidthPx)
                                  : box.width;
  fitConstraints.maxHeightPx =
      constraints.maxHeightPx ? std::min(box.height, *constraints.maxHeightPx)
                              : box.height;
  result.fitted =
      text::fit(utf8, text::FontManager::instance().getFont(fontName),
                fitConstraints, cache);
  const auto font = text::FontManager::instance().getFont(fontName);
  for (auto &glyph : result.fitted.shaping.glyphs) {
    const auto byte =
        result.fitted.shaping.clusters[glyph.clusterIndex].byteStart;
    for (const auto &range : decoratedRanges) {
      if (byte >= range.start && byte < range.end) {
        glyph.decorations |= range.decorations;
      }
    }
    if (hasDecoration(glyph.decorations, Decoration::Superscript)) {
      glyph.clusterTop -= font->metrics().ascent * 0.35F;
    } else if (hasDecoration(glyph.decorations, Decoration::Subscript)) {
      glyph.clusterTop += font->metrics().lineHeight * 0.2F;
    }
  }
  result.box = {box.left, box.bottom + box.height - *fitConstraints.maxHeightPx,
                *fitConstraints.maxWidthPx, *fitConstraints.maxHeightPx};
  const ScopedClip clip(*this, result.box);
  if (result.box.width > 0.0F && result.box.height > 0.0F) {
    drawText(state, result.box.left, result.box.bottom + result.box.height,
             result.fitted.shaping, colour, background);
  }
  return result;
}

void Canvas::addText(RenderState &state, const ui::Rect box,
                     const text::FittedText &fitted, const std::uint32_t colour,
                     const std::uint32_t background) {
  const ScopedClip clip(*this, box);
  if (box.width <= 0.0F || box.height <= 0.0F) {
    return;
  }
  const auto font = text::FontManager::instance().getFont(fontName);
  if (!font) {
    return;
  }
  const auto &fm = font->metrics();
  const float capHeight =
      fm.capHeight > 0.0F ? fm.capHeight : fm.ascent * 0.72F;
  const float xHeight = fm.xHeight > 0.0F ? fm.xHeight : fm.ascent * 0.52F;
  static_cast<void>(xHeight);
  bool hasDescender = false;
  for (const auto &g : fitted.shaping.glyphs) {
    if (!g.chr.empty() &&
        (g.chr[0] == 'g' || g.chr[0] == 'j' || g.chr[0] == 'p' ||
         g.chr[0] == 'q' || g.chr[0] == 'y')) {
      hasDescender = true;
      break;
    }
  }
  // Baseline calculation in Y-up canvas coordinates:
  float drawTop  = box.bottom + box.height;
  float drawLeft = box.left;
  if (box.height > capHeight) {
    const float baselineY =
        hasDescender
            ? box.bottom +
                  std::round((box.height - (fm.ascent + std::abs(fm.descent))) *
                                 0.5F +
                             std::abs(fm.descent))
            : box.bottom + std::round((box.height - capHeight) * 0.5F);
    drawTop  = baselineY + fm.ascent;
    drawLeft = box.left + std::round((box.width - fitted.widthPx) * 0.5F);
    drawTop  = text::centredBlockTop(box.bottom, box.height, drawTop,
                                     fm.ascent + std::abs(fm.descent), fitted);
  }
  drawText(state, drawLeft, drawTop, fitted.shaping, colour, background);
}

void Canvas::commit() {
  if (!backing.empty()) {
    pool->release(backing);
    backing = {};
  }
  committedInstances = pendingInstances;
  if (0 != committedInstances) {
    backing = pool->reserve(committedInstances);
    pool->write(backing, 0, std::span<const std::byte>(rows));
  }

  if (!imageBacking.empty()) {
    imagePool->release(imageBacking);
    imageBacking = {};
  }
  committedImageInstances = pendingImageInstances;
  if (0 != committedImageInstances) {
    imageBacking = imagePool->reserve(committedImageInstances);
    imagePool->write(imageBacking, 0, std::span<const std::byte>(imageRows));
  }
}

void Canvas::draw(RenderState &state, const glm::mat4 &transform,
                  const float opacity) const {
  if (0 != committedInstances && pipeline.valid()) {
    state.device->bindPipeline(pipeline);
    state.device->bindAtlasTexture(state.glyphCache.textureHandle());
    const render::DrawUniforms uniforms{
        .mvp = toArray(transform), .opacity = opacity, .identity = identity};
    state.device->drawGlyphs(uniforms, pool->buffer(),
                             pool->byteOffset(backing), committedInstances);
  }

  if (0 != committedImageInstances && imagePipeline.valid() &&
      imageAtlas.valid()) {
    state.device->bindPipeline(imagePipeline);
    state.device->bindAtlasTexture(imageAtlas);
    const render::DrawUniforms uniforms{
        .mvp = toArray(transform), .opacity = opacity, .identity = identity};
    state.device->drawGlyphs(uniforms, imagePool->buffer(),
                             imagePool->byteOffset(imageBacking),
                             committedImageInstances);
  }
}

} // namespace gleditor
