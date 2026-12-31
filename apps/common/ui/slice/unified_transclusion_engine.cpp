/**
 * @file unified_transclusion_engine.cpp
 * @brief Implementation of UnifiedTransclusionEngine.
 */
#include "unified_transclusion_engine.hpp"

#include <algorithm>
#include <cstring>
#include <format>
#include <optional>
#include <stdexcept>

#include <gleditor/logging.hpp>
#include <queue>
#include <set>
#include <utility>

#include "common/xanadu/transcopyright_logic.hpp"
#include "common/xanadu/zigzag/cell_views.hpp"
#include "common/xanadu/zigzag/dimension_registry.hpp"

namespace zigzag {

UnifiedTransclusionEngine::UnifiedTransclusionEngine(xanadu::Store &store)
    : store_(store) {
  manifold_.setStore(&store_);
  syncIncremental();
}

UnifiedTransclusionEngine::UnifiedTransclusionEngine(
    xanadu::Store &store, const xanadu::MicroversionId &version)
    : store_(store) {
  manifold_.setStore(&store_);
  syncTo(version);
}

void UnifiedTransclusionEngine::syncTo(const xanadu::MicroversionId &version) {
  manifold_              = store_.rebuildManifold(version);
  head_                  = version;
  lastSyncedHead_        = version;
  const auto &ops        = store_.segmentedOps();
  const auto targetIndex = ops.indexOf(version);
  if (targetIndex) {
    lastSyncedOpIndex_ = *targetIndex;
  } else {
    // rebuildManifold() deliberately folds the longest recorded prefix of an
    // unknown version path. Keep incremental replay at that same prefix.
    lastSyncedOpIndex_ = 0;
    for (const auto &step : version.path()) {
      if (const auto stepIndex = ops.indexOf(step)) {
        lastSyncedOpIndex_ = *stepIndex;
      } else {
        break;
      }
    }
  }
  lastStoreOpCount_ = static_cast<std::uint32_t>(store_.segmentedOps().size());
  dirtyFormatCells_.clear();
  clearShapingCache();
  updateFormatFlags();
}

void UnifiedTransclusionEngine::syncIncremental() {
  // A fold, not a projection. buildCellFromOp() used to synthesise a cell from
  // *every* operation -- an Insert included -- and then hand-build d.ops_time,
  // d.ops_dag and d.transclude ranks by writing into those cells directly. None
  // of that can survive a model where a CellRef is the index of the operation
  // that minted the cell: a text insert mints no cell, and a rank is structure,
  // which is now an operation rather than a field somebody assigns.
  //
  // So a xanadoc's pieces become cells only when something mints them --
  // sliceToStore() in xanadu_projector, or the makeCell/setLink verbs -- and
  // this walks new operations handing each to the manifold, which ignores the
  // kinds that are not Structure. §7's "d.transclude maintained as a stored
  // rank at write time" is the same point from the other side: the rank is
  // minted where the transclusion is recorded, not invented where it is
  // displayed.
  const auto parent = lastSyncedHead_;
  const auto &ops   = store_.segmentedOps();
  const auto total  = static_cast<std::uint32_t>(ops.size());
  const auto target = head_.isZero() && total > 0 ? *ops.idOf(total) : head_;
  for (auto idx = lastSyncedOpIndex_ + 1; idx <= total; idx++) {
    // Spool order interleaves branches; only the named ancestry belongs in
    // this replay product. The index still advances past skipped siblings.
    const auto version = *ops.idOf(idx);
    if (version != target && !version.isAncestorOf(target)) continue;
    if (const auto *const node = ops.get(idx); nullptr != node) {
      // A refused operation is counted by the manifold (refusedOps()) and
      // leaves it unchanged; the render sync has nothing more to do about it.
      if (const auto folded = manifold_.applyStructure(idx, *node); !folded) {
        GLEDITOR_LOG_DEBUG("zigzag.sync", "fold refused op {}: {}", idx,
                           zigzag::toString(folded.error()));
      }
      if (node->kind == xanadu::OpKind::Structure) {
        dirtyFormatCells_.insert(idx);
        if (const auto source = zigzag::present(node->sourceOpIndex)) {
          dirtyFormatCells_.insert(*source);
        }
        if (const auto target = zigzag::present(node->to)) {
          dirtyFormatCells_.insert(*target);
        }
      }
    }
  }
  lastSyncedOpIndex_ = total;
  head_              = target;
  lastStoreOpCount_  = total;

  const auto currentFormatLinks = countFormatLinks();
  if (currentFormatLinks != lastFormatLinkCount_) {
    updateFormatFlags();
  } else if (!dirtyFormatCells_.empty()) {
    const xanadu::FormatResolver resolver(store_);
    for (const auto cell : dirtyFormatCells_) {
      if (manifold_.contains(cell)) {
        const auto flags = resolver.computeCellFormatFlags(manifold_, cell);
        manifold_.setFormatFlags(cell, flags);
      }
    }
    dirtyFormatCells_.clear();
  }
  lastSyncedHead_ = head_;
  if (authoredCommitHandler_ && parent != head_) {
    authoredCommitHandler_(parent, head_);
  }
}

void UnifiedTransclusionEngine::ensureSliceBegun() {
  if (store_.homeCell()) {
    return;
  }
  head_ = store_.sliceGenesis(head_);
  syncIncremental();
}

DimRef UnifiedTransclusionEngine::dimensionFor(const std::string_view name) {
  const auto dim =
      DimensionRegistry::instance().getOrCreate(store_, head_, manifold_, name);
  if (!dim) {
    throw std::invalid_argument("A dimension name must not be empty");
  }
  syncIncremental();
  return *dim;
}

CellRef UnifiedTransclusionEngine::addCell(const std::string_view text) {
  // Minting, where this used to be filing: a cell cannot exist without the
  // operation that names it, so adding one is recording one.
  ensureSliceBegun();
  head_ = store_.makeCell(head_, text);
  syncIncremental();
  return store_.cellRefOf(head_).value();
}

std::optional<CellRef> UnifiedTransclusionEngine::addCellFromSpans(
    const std::span<const xanadu::PrimediaSpan> spans) {
  if (spans.empty()) return std::nullopt;
  ensureSliceBegun();
  head_ = store_.makeCell(head_, spans.front());
  syncIncremental();
  const auto cell  = store_.cellRefOf(head_).value();
  std::uint64_t at = spans.front().length;
  for (const auto &span : spans.subspan(1)) {
    head_ = store_.spliceCellSpan(head_, cell, at, 0, span);
    syncIncremental();
    at += span.length;
  }
  return cell;
}

void UnifiedTransclusionEngine::updateCellText(const CellRef cell,
                                               const std::string_view text) {
  if (zigzag::noCell == cell) {
    return;
  }
  ensureSliceBegun();
  head_ = store_.setCellText(head_, cell, text);
  syncIncremental();
}

void UnifiedTransclusionEngine::setCold(const CellRef cell, ColdCell cold) {
  cold_[cell] = std::move(cold);
}

gleditor::cpp26::optional<const UnifiedTransclusionEngine::ColdCell &>
UnifiedTransclusionEngine::coldOf(const CellRef cell) const noexcept {
  const auto found = cold_.find(cell);
  if (found == cold_.end()) {
    return gleditor::cpp26::nullopt;
  }
  return found->second;
}

bool UnifiedTransclusionEngine::isCellLocked(
    const CellRef cell) const noexcept {
  if (const auto cold = coldOf(cell)) {
    if (cold->resolutionStatus ==
        xanadu::ResolutionStatus::TranscopyrightLocked) {
      return true;
    }
  }
  const auto spans = manifold_.contentOf(cell);
  if (!spans.empty()) {
    const auto res = store_.resolve(spans.front());
    if (res.status == xanadu::ResolutionStatus::TranscopyrightLocked) {
      return true;
    }
  }
  return false;
}

std::optional<xanadu::TranscopyrightDescriptor>
UnifiedTransclusionEngine::cellRoyalty(const CellRef cell) const noexcept {
  if (const auto cold = coldOf(cell)) {
    if (cold->transcopyrightInfo.has_value()) {
      return cold->transcopyrightInfo;
    }
  }
  const auto spans = manifold_.contentOf(cell);
  if (!spans.empty()) {
    const auto res = store_.resolve(spans.front());
    if (res.lockInfo.has_value()) {
      return res.lockInfo;
    }
  }
  return std::nullopt;
}

bool UnifiedTransclusionEngine::unlockTranscopyright(const CellRef cell) {
  const auto spans = manifold_.contentOf(cell);
  if (spans.empty()) {
    return false;
  }
  const auto &span = spans.front();
  const auto res   = store_.resolve(span);
  const auto cold  = coldOf(cell);
  if (res.status != xanadu::ResolutionStatus::TranscopyrightLocked ||
      !res.lockInfo.has_value()) {
    if (!cold || !cold->transcopyrightInfo.has_value() ||
        cold->resolutionStatus !=
            xanadu::ResolutionStatus::TranscopyrightLocked) {
      return false;
    }
  }
  const auto &tc =
      res.lockInfo.has_value() ? *res.lockInfo : *cold->transcopyrightInfo;
  const auto cek =
      xanadu::TranscopyrightLogic::deriveDeterministicTestCek(tc.keyId);
  const auto count = span.length > 0 ? span.length : 1U;
  const auto cost  = tc.computeCost(count);
  if (!store_.contentResolver().unlockTranscopyright(tc.keyId, cek, cost,
                                                     tc.currencySymbol)) {
    return false;
  }
  auto &coldEntry            = cold_[cell];
  coldEntry.resolutionStatus = xanadu::ResolutionStatus::VerifiedBytes;
  shapingCache_.clear();
  return true;
}

void UnifiedTransclusionEngine::linkCells(const CellRef a,
                                          const std::optional<CellRef> b,
                                          const DimRef dim,
                                          const DimVector dir) {
  if (zigzag::noCell == a || zigzag::noCell == dim) {
    return;
  }
  // One operation, not two writes. The reciprocal edge is what the fold means
  // by a link rather than a second thing to remember to set -- which is what
  // the four-line pos-then-neg dance this replaces kept getting right by hand.
  head_ = store_.setLink(head_, a, dim, dir, b);
  syncIncremental();
}

void UnifiedTransclusionEngine::linkCells(const CellRef a,
                                          const std::optional<CellRef> b,
                                          const DimOrdinal dim,
                                          const DimVector dir) {
  linkCells(a, b, dimensionFor(dimOrdinalToString(dim)), dir);
}

void UnifiedTransclusionEngine::linkCells(const CellRef a,
                                          const std::optional<CellRef> b,
                                          const DimID &dim,
                                          const DimVector dir) {
  linkCells(a, b, dimensionFor(dim), dir);
}

void UnifiedTransclusionEngine::unlinkPositive(const CellRef a,
                                               const DimOrdinal dim) {
  linkCells(a, std::nullopt, dim, DimVector::POS);
}

zigzag::SlotRef
UnifiedTransclusionEngine::findCell(const CellRef cell) const noexcept {
  if (isEphemeral(cell)) {
    // An ephemeral d.meta-dims cell reads as its dimension's slot under its
    // own name; the copy lives in one mutable scratch slot, so the reference
    // answered here is valid until the next findCell() of an ephemeral cell.
    const auto it = ephemeralSlots_.find(cell);
    if (it == ephemeralSlots_.end()) {
      return {};
    }
    const auto *dimension = std::get_if<DimRef>(&it->second.dimension);
    if (!dimension) {
      ephemeralCellSlotDummy_         = {};
      ephemeralCellSlotDummy_.birthOp = cell;
      return ephemeralCellSlotDummy_;
    }
    return manifold_.slot(*dimension)
        .transform(
            [&](const zigzag::CellSlot &master) -> const zigzag::CellSlot & {
              ephemeralCellSlotDummy_         = master;
              ephemeralCellSlotDummy_.birthOp = cell;
              return ephemeralCellSlotDummy_;
            });
  }
  return manifold_.slot(cell);
}

MetaDimensionRange
UnifiedTransclusionEngine::metaDimensionsOf(const CellRef cell) const {
  const bool exists = manifold_.contains(cell);
  return {exists ? manifold_.dimensionsOf(cell) : std::span<const DimLink>{},
          exists};
}

CellRef UnifiedTransclusionEngine::getOrCreateEphemeralCell(
    const CellRef parent, const std::size_t index, const DimensionQuery dim,
    const std::size_t total) const {
  const auto key = std::pair{parent, index};
  if (const auto it = ephemeralByParentAndIndex_.find(key);
      it != ephemeralByParentAndIndex_.end()) {
    return it->second;
  }
  const CellRef ephId    = ephemeralBit | nextEphemeralId_++;
  ephemeralSlots_[ephId] = EphemeralMetaDimSlot{
      .parentCell = parent,
      .dimension  = dim,
      .index      = index,
      .totalCount = total,
  };
  ephemeralByParentAndIndex_[key] = ephId;
  return ephId;
}

std::optional<CellRef>
UnifiedTransclusionEngine::linked(const CellRef from, const DimensionQuery dim,
                                  const DimVector dir) const {
  const auto *storedDim = std::get_if<DimRef>(&dim);
  if (from == noCell || (storedDim && *storedDim == noCell)) {
    return std::nullopt;
  }

  const bool metaDim  = std::holds_alternative<MetaDimensions>(dim);
  const auto cloneDim = DimensionRegistry::instance().get(manifold_, "d.clone");

  if (isEphemeral(from)) {
    const auto it = ephemeralSlots_.find(from);
    if (it == ephemeralSlots_.end()) {
      return std::nullopt;
    }
    const auto &slot = it->second;

    if (metaDim) {
      if (dir == DimVector::POS) {
        if (slot.index + 1 < slot.totalCount) {
          const auto mDims = metaDimensionsOf(slot.parentCell);
          if (slot.index + 1 < mDims.size()) {
            return getOrCreateEphemeralCell(slot.parentCell, slot.index + 1,
                                            mDims[slot.index + 1],
                                            slot.totalCount);
          }
        }
        return std::nullopt;
      }
      if (slot.index > 0) {
        const auto mDims = metaDimensionsOf(slot.parentCell);
        if (slot.index - 1 < mDims.size()) {
          return getOrCreateEphemeralCell(slot.parentCell, slot.index - 1,
                                          mDims[slot.index - 1],
                                          slot.totalCount);
        }
      }
      return slot.parentCell;
    }

    if (cloneDim && storedDim && *storedDim == *cloneDim) {
      if (dir == DimVector::NEG) {
        if (const auto *master = std::get_if<DimRef>(&slot.dimension)) {
          return *master;
        }
        return std::nullopt;
      }
      return std::nullopt;
    }

    return std::nullopt;
  }

  if (metaDim) {
    if (dir == DimVector::POS) {
      const auto mDims = metaDimensionsOf(from);
      if (!mDims.empty()) {
        return getOrCreateEphemeralCell(from, 0, mDims[0], mDims.size());
      }
    }
    return std::nullopt;
  }

  return manifold_.linked(from, *storedDim, dir);
}

std::optional<CellRef>
UnifiedTransclusionEngine::cloneMaster(const CellRef cell,
                                       const DimRef cloneDim) const {
  // An ephemeral d.meta-dims cell is a clone of the dimension it stands for.
  if (isEphemeral(cell)) {
    const auto it = ephemeralSlots_.find(cell);
    if (it != ephemeralSlots_.end()) {
      if (const auto *master = std::get_if<DimRef>(&it->second.dimension)) {
        return *master;
      }
      return std::nullopt;
    }
    return std::nullopt;
  }
  return manifold_.cloneMaster(cell, cloneDim);
}

bool UnifiedTransclusionEngine::isProtected(const CellRef cell) const {
  if (cell == noCell || isEphemeral(cell)) {
    return true;
  }
  if (cell == manifold_.home() || cell == manifold_.dimsDimension()) {
    return true;
  }
  for (const auto dim : manifold_.dimensions()) {
    if (cell == dim) {
      return true;
    }
  }
  const auto dimsDim = manifold_.dimsDimension();
  if (dimsDim) {
    if (manifold_.linked(cell, *dimsDim, DimVector::NEG) ||
        manifold_.linked(cell, *dimsDim, DimVector::POS)) {
      return true;
    }
  }
  return false;
}

bool UnifiedTransclusionEngine::validate2RankManifold(
    std::string *const errorOut) const {
  // The fold maintains this, so a failure here means the manifold has drifted
  // from what its operations say rather than that a caller linked carelessly --
  // which is why it is worth keeping after the hand-written link code went.
  // Manifold::verifyAgainstFullRebuild() is the other half of the same check.
  for (const auto &slot : manifold_.cells()) {
    for (const auto &link : manifold_.dimensionsOf(slot.birthOp)) {
      if (link.neighbor(DimVector::POS)) {
        const auto backlink =
            manifold_.linked(link.pos, link.dim, DimVector::NEG);
        if (!backlink || *backlink != slot.birthOp) {
          if (nullptr != errorOut) {
            *errorOut = std::format(
                "cell {} posward on dimension {} names {}, whose negward is "
                "{}",
                slot.birthOp, link.dim, link.pos,
                backlink ? std::to_string(*backlink) : "none");
          }
          return false;
        }
      }
      if (link.neighbor(DimVector::NEG)) {
        const auto backlink =
            manifold_.linked(link.neg, link.dim, DimVector::POS);
        if (!backlink || *backlink != slot.birthOp) {
          if (nullptr != errorOut) {
            *errorOut = std::format(
                "cell {} negward on dimension {} names {}, whose posward is "
                "{}",
                slot.birthOp, link.dim, link.neg,
                backlink ? std::to_string(*backlink) : "none");
          }
          return false;
        }
      }
    }
  }
  return true;
}

std::string
UnifiedTransclusionEngine::resolveCellText(const CellRef cell) const {
  if (isEphemeral(cell)) {
    const auto it = ephemeralSlots_.find(cell);
    if (it != ephemeralSlots_.end()) {
      if (const auto *master = std::get_if<DimRef>(&it->second.dimension)) {
        return resolveCellText(*master);
      }
      return "d.meta-dims";
    }
    return "";
  }
  if (const auto cold = coldOf(cell)) {
    if (cold->resolutionStatus == xanadu::ResolutionStatus::WithheldRedacted) {
      return "[Redacted - Withheld]";
    }
    if (cold->resolutionStatus ==
        xanadu::ResolutionStatus::TranscopyrightLocked) {
      if (cold->transcopyrightInfo) {
        return "[🔒 " +
               std::to_string(cold->transcopyrightInfo->priceAtomicUnits) +
               " " + cold->transcopyrightInfo->currencySymbol + "]";
      }
      return "[🔒 Locked]";
    }
  } else {
    const auto spans = manifold_.contentOf(cell);
    if (!spans.empty()) {
      const auto res = store_.resolve(spans.front());
      if (res.status == xanadu::ResolutionStatus::WithheldRedacted) {
        return "[Redacted - Withheld]";
      }
      if (res.status == xanadu::ResolutionStatus::TranscopyrightLocked) {
        if (res.lockInfo) {
          return "[🔒 " + std::to_string(res.lockInfo->priceAtomicUnits) + " " +
                 res.lockInfo->currencySymbol + "]";
        }
        return "[🔒 Locked]";
      }
    }
  }
  return manifold_.textOf(cell, store_);
}

std::string_view UnifiedTransclusionEngine::resolveLocalCellView(
    const CellRef cell) const noexcept {
  // Zero-copy only for a cell whose content is a single local span. Once a
  // cell has been edited its content is several spans (U3), and there is no
  // contiguous memory to hand back a view of -- so this answers nothing rather
  // than a prefix, and the caller falls back to resolveCellText().
  const auto run = manifold_.contentOf(cell);
  if (run.size() != 1 || run.front().empty() || !run.front().isLocal()) {
    return {};
  }
  return store_.primedia().readView(run.front());
}

const PageShaping &UnifiedTransclusionEngine::shapedPage(
    const std::string_view text, const gleditor::text::FontFacePtr &font,
    const gleditor::text::LayoutOptions &opts) {
  return shapingCache_.page(text, font, opts);
}

UnifiedTransclusionEngine::RenderInstanceBatch
UnifiedTransclusionEngine::stageVisibleCells(
    const RenderSliceRequest &req, const gleditor::text::FontFacePtr &font,
    gleditor::GlyphCache &glyphCache) {
  RenderInstanceBatch batch;
  if (!req.focusCellId || !manifold_.contains(*req.focusCellId) || !font) {
    return batch;
  }

  // The axes are named in the request and are cells here, so each is resolved
  // once per pass rather than per hop: a dimension is found by walking the
  // d.dims rank, which is cheap but not free.
  const auto axis = [this](const std::string_view name) {
    return DimensionRegistry::instance().get(manifold_, name);
  };
  const auto axisX = axis(req.axisX);
  const auto axisY = axis(req.axisY);
  const auto axisZ = axis(req.axisZ);

  const CellRef startId = *req.focusCellId;

  // Breadth-first collection along requested spatial dimensions reusing scratch
  // buffers
  traversalScratch_.visitedList.clear();
  traversalScratch_.visitedSet.clear();
  traversalScratch_.queue.clear();

  traversalScratch_.queue.emplace_back(startId, 0);
  traversalScratch_.visitedSet.insert(startId);
  traversalScratch_.visitedList.push_back(startId);

  const int maxRadius = std::max({req.radiusX, req.radiusY, req.radiusZ, 1});

  std::size_t queueHead = 0;
  while (queueHead < traversalScratch_.queue.size()) {
    const auto [currId, dist] = traversalScratch_.queue[queueHead++];

    if (dist >= maxRadius) {
      continue;
    }

    const auto cell = findCell(currId);
    if (!cell) {
      continue;
    }

    const auto checkNeighbor = [&](const std::optional<CellRef> neighbor) {
      if (neighbor && traversalScratch_.visitedSet.insert(*neighbor).second &&
          findCell(*neighbor)) {
        traversalScratch_.visitedList.push_back(*neighbor);
        traversalScratch_.queue.emplace_back(*neighbor, dist + 1);
      }
    };

    for (const auto &dim : {axisX, axisY, axisZ}) {
      if (dim) {
        checkNeighbor(linked(currId, *dim, DimVector::POS));
        checkNeighbor(linked(currId, *dim, DimVector::NEG));
      }
    }
  }

  // Layout and stage glyph quads for all visited cells.
  // Lazily construct FormatResolver only if at least one visited cell has
  // formatFlags != 0.
  std::optional<xanadu::FormatResolver> formatResolver;

  for (const CellID cid : traversalScratch_.visitedList) {
    const std::string text = resolveCellText(cid);
    if (text.empty()) {
      continue;
    }

    const auto cell = findCell(static_cast<CellRef>(cid));

    gleditor::text::LayoutOptions opts{.maxWidthPx      = 380.0F,
                                       .maxHeightPx     = 240.0F,
                                       .singleParagraph = false,
                                       .ellipsize       = true,
                                       .decoratedRanges = {}};

    if (__builtin_expect(cell && cell->formatFlags == 0, 1)) {
      // Fast path: standard font, no formatting lookups, zero allocations
    } else {
      // Slow path: resolve exact DecoratedRange via FormatResolver constructed
      // on demand
      if (!formatResolver) {
        formatResolver.emplace(store_);
      }
      auto formatRes =
          formatResolver->resolveCell(manifold_, static_cast<CellRef>(cid));
      opts.decoratedRanges = std::move(formatRes.decoratedRanges);
      opts.blockStyles     = std::move(formatRes.blockStyles);
    }

    // Shaping the same unchanged text again every frame is what a staging
    // pass used to spend nearly all of its time on. The glyph cache lookups
    // below still run each time, because their atlas coordinates move when
    // the atlas grows and a cached copy of them would go stale.
    const auto &shaping = shapedPage(text, font, opts);

    // Why a cell is not showing its content is a render-side fact and lives in
    // the cold table, not in the slot: a withheld span and a paid-for one are
    // the same address until the reader's keys say otherwise.
    std::uint32_t paperCol = Doc::VBORow::color(25);
    if (const auto cold = coldOf(cid); cold.has_value()) {
      if (cold->resolutionStatus ==
          xanadu::ResolutionStatus::WithheldRedacted) {
        paperCol = Doc::VBORow::color3(17, 24, 39);
      } else if (cold->resolutionStatus ==
                 xanadu::ResolutionStatus::TranscopyrightLocked) {
        paperCol = Doc::VBORow::color3(245, 158, 11);
      }
    } else if (isCellLocked(cid)) {
      paperCol = Doc::VBORow::color3(245, 158, 11);
    }

    for (const auto &glyph : shaping.glyphs) {
      const auto sizesPlaced = glyphCache.put(
          glyph.chr, font, gleditor::decorationSetFor(glyph.decorations));
      if (!sizesPlaced) {
        // One glyph the atlas cannot take is one glyph not drawn; the rest of
        // the cell still is.
        GLEDITOR_LOG_DEBUG("render.glyphs", "skipping a glyph: {}",
                           toString(sizesPlaced.error()));
        continue;
      }
      const auto &sizes = *sizesPlaced;
      Doc::VBORow row{};
      row.pos = {glyph.clusterLeft, glyph.clusterTop};
      row.foreground =
          Doc::VBORow::ink(Doc::VBORow::color(230), Doc::VBORow::onText, false);
      row.atlas = Doc::VBORow::atlasAt(
          static_cast<unsigned int>(sizes.texCoords.topLeft.x),
          static_cast<unsigned int>(sizes.texCoords.topLeft.y));
      const auto w =
          static_cast<unsigned int>(std::to_underlying(sizes.dims.width));
      const auto h =
          static_cast<unsigned int>(std::to_underlying(sizes.dims.height));
      row.quad =
          Doc::VBORow::box(static_cast<unsigned char>(sizes.layer), w, h, 0);
      row.paper = Doc::VBORow::paperAt(paperCol, 0);
      batch.rows.push_back(row);
    }
  }

  batch.instanceCount = batch.rows.size();
  return batch;
}

std::optional<std::size_t> UnifiedTransclusionEngine::stageIntoStreamBuffer(
    const RenderSliceRequest &req, const gleditor::text::FontFacePtr &font,
    gleditor::GlyphCache &glyphCache, render::IStreamBuffer &streamBuffer) {
  const auto batch = stageVisibleCells(req, font, glyphCache);
  if (batch.rows.empty()) {
    return std::nullopt;
  }

  const std::size_t bytes = batch.rows.size() * sizeof(Doc::VBORow);
  auto chunk              = streamBuffer.allocate(bytes);
  if (!chunk.ptr) {
    return std::nullopt;
  }

  std::memcpy(chunk.ptr, batch.rows.data(), bytes);
  streamBuffer.flushAndUnmap(chunk.offset, bytes);
  return chunk.offset;
}

UnifiedTransclusionEngine::ShapingCacheStats
UnifiedTransclusionEngine::shapingCacheStats() const noexcept {
  return shapingCache_.stats();
}

void UnifiedTransclusionEngine::clearShapingCache() noexcept {
  shapingCache_.clear();
}

std::size_t UnifiedTransclusionEngine::countFormatLinks() const noexcept {
  return static_cast<std::size_t>(std::ranges::count_if(
      store_.linkView(), xanadu::links::ofType(xanadu::LinkType::Format)));
}

void UnifiedTransclusionEngine::updateFormatFlags() {
  const xanadu::FormatResolver resolver(store_);
  resolver.updateManifoldFormatFlags(manifold_);
  lastFormatLinkCount_ = countFormatLinks();
  lastStoreOpCount_ = static_cast<std::uint32_t>(store_.segmentedOps().size());
  dirtyFormatCells_.clear();
  ++formatRescanCount_;
}

} // namespace zigzag
