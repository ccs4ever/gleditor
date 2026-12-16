#!/usr/bin/env bash
# tools/create-sample-xanadocs.sh
# Generate all sample Xanadocs by invoking the xuzz application directly in headless mode.
#
# Every invocation binds the same permascroll, because these samples are one
# author's documents and a document holds no primedia of its own: what makes
# xanadoc_b's quotation of xanadoc_a a transclusion rather than a copy is that
# both name the same address in it. This used to be a --dump-permascroll after
# each run and a --permascroll before the next, writing the whole scroll out
# and reading it back a dozen times; the permascroll persists itself now, so
# binding it is the whole of it.

set -euo pipefail

# shellcheck source=tools/xdg-redirect.sh
. "$(dirname "$0")/xdg-redirect.sh"

XUZZ="./build/xuzz"
BASE_DIR="tests/samples/xudu"
SOURCES_DIR="${BASE_DIR}/sources"
PERMA="${BASE_DIR}/permascroll"
XUZZ_BASE_DIR="tests/samples/xuzz"
XUZZ_PERMA="${XUZZ_BASE_DIR}/slice_then_xanadoc/permascroll"

if [[ ! -x "${XUZZ}" ]]; then
  echo "Error: ${XUZZ} not found or not executable. Build it first with: make -j\$(nproc) xuzz" >&2
  exit 1
fi

echo "==> Creating sample Xanadocs using ${XUZZ}..."

# Clean target directories and old scroll
rm -rf "${BASE_DIR}/core_hypertext" "${BASE_DIR}/multimedia" "${BASE_DIR}/beams" "${PERMA}" \
  "${XUZZ_BASE_DIR}/slice_then_xanadoc"
mkdir -p "${BASE_DIR}/core_hypertext" "${BASE_DIR}/multimedia" "${BASE_DIR}/beams"

# -----------------------------------------------------------------------------
# 1. Core Hypertext
# -----------------------------------------------------------------------------
echo "--> Creating Core Hypertext sample stores..."

# xanadoc_a (Doc A base)
${XUZZ} "${BASE_DIR}/core_hypertext/xanadoc_a" \
  --permascroll "${PERMA}" \
  --import "${SOURCES_DIR}/literary_machines_doc_a.txt" \
  --export-osmic --headless

# xanadoc_b (Doc B with transcluded quote from Doc A)
${XUZZ} "${BASE_DIR}/core_hypertext/xanadoc_b" \
  --permascroll "${PERMA}" \
  --import "${SOURCES_DIR}/intertwingularity_doc_b_prefix.txt" \
  --open-store "${BASE_DIR}/core_hypertext/xanadoc_a" \
  --transclude-text "1@EVERYTHING IS DEEPLY INTERTWINGLED,0:append" \
  --insert-text "0:append:${SOURCES_DIR}/intertwingularity_doc_b_suffix.txt" \
  --export-osmic --headless

# Update xanadoc_a with all 8 author links pointing to Doc B spans
${XUZZ} "${BASE_DIR}/core_hypertext/xanadoc_a" \
  --permascroll "${PERMA}" \
  --open-store "${BASE_DIR}/core_hypertext/xanadoc_b" \
  --link "0@Links must be two-way and visible:35,1:0:60:comment:author:Theodor_Holm_Nelson" \
  --link "0@The Docuverse Continuum:50,1@Section C: The Eightfold Relational Taxonomy:44:illustration:author:Theodor_Holm_Nelson" \
  --link "0@By 'hypertext' I mean:40,1@Section B: Dialectic Critique:45:disagreement:author:Theodor_Holm_Nelson" \
  --link "0:0:47,1:0:60:authorship:author:Theodor_Holm_Nelson" \
  --link "0@EVERYTHING IS DEEPLY INTERTWINGLED,1@EVERYTHING IS DEEPLY INTERTWINGLED:quotation:author:Theodor_Holm_Nelson" \
  --link "0@Transclusion is not copy-and-paste:35,1@Xanadu replaces static URLs:40:other:author:Theodor_Holm_Nelson" \
  --format-link "0@EVERYTHING IS DEEPLY INTERTWINGLED:34:bold:author:Theodor_Holm_Nelson" \
  --dimension-link "0@The Docuverse Continuum:37,1@Section C: The Eightfold Relational Taxonomy:34:dimension:d.concept" \
  --export-osmic --headless

# unified_store (both docs, transclusion, and all 8 link types in one store)
${XUZZ} "${BASE_DIR}/core_hypertext/unified_store" \
  --permascroll "${PERMA}" \
  --import "${SOURCES_DIR}/literary_machines_doc_a.txt" \
  --import-branch "${SOURCES_DIR}/intertwingularity_doc_b_prefix.txt" \
  --transclude-text "0@EVERYTHING IS DEEPLY INTERTWINGLED,1:append" \
  --insert-text "1:append:${SOURCES_DIR}/intertwingularity_doc_b_suffix.txt" \
  --link "0@Links must be two-way and visible:35,1:0:60:comment:author:Theodor_Holm_Nelson" \
  --link "0@The Docuverse Continuum:50,1@Section C: The Eightfold Relational Taxonomy:44:illustration:author:Theodor_Holm_Nelson" \
  --link "0@By 'hypertext' I mean:40,1@Section B: Dialectic Critique:45:disagreement:author:Theodor_Holm_Nelson" \
  --link "0:0:47,1:0:60:authorship:author:Theodor_Holm_Nelson" \
  --link "0@EVERYTHING IS DEEPLY INTERTWINGLED,1@EVERYTHING IS DEEPLY INTERTWINGLED:quotation:author:Theodor_Holm_Nelson" \
  --link "0@Transclusion is not copy-and-paste:35,1@Xanadu replaces static URLs:40:other:author:Theodor_Holm_Nelson" \
  --format-link "0@EVERYTHING IS DEEPLY INTERTWINGLED:34:bold:author:Theodor_Holm_Nelson" \
  --dimension-link "0@The Docuverse Continuum:37,1@Section C: The Eightfold Relational Taxonomy:34:dimension:d.concept" \
  --export-osmic --headless

# -----------------------------------------------------------------------------
# 2. Multimedia Demonstrations
# -----------------------------------------------------------------------------
echo "--> Creating Multimedia sample stores..."

# 01_multipage_pdf
${XUZZ} "${BASE_DIR}/multimedia/01_multipage_pdf" \
  --permascroll "${PERMA}" \
  --import "tests/samples/multipage.pdf" \
  --export-osmic --headless

# 02_pdf_linked_xanadoc
${XUZZ} "${BASE_DIR}/multimedia/02_pdf_linked_xanadoc" \
  --permascroll "${PERMA}" \
  --import "tests/samples/multipage.pdf" \
  --import-branch "${SOURCES_DIR}/multipage_pdf_review.txt" \
  --link "0:0:19,1:0:70:comment:author:reviewer" \
  --link "0:20:18,1:100:65:quotation:author:reviewer" \
  --export-osmic --headless

# 03_mixed_text_image
${XUZZ} "${BASE_DIR}/multimedia/03_mixed_text_image" \
  --permascroll "${PERMA}" \
  --import "tests/samples/sample_image.png" \
  --import-branch "${SOURCES_DIR}/mixed_text_image.txt" \
  --transclude "0:0:228,1:append" \
  --export-osmic --headless

# 04_audio_doc
${XUZZ} "${BASE_DIR}/multimedia/04_audio_doc" \
  --permascroll "${PERMA}" \
  --import "tests/samples/sample_audio.wav" \
  --export-osmic --headless

# 05_video_doc
${XUZZ} "${BASE_DIR}/multimedia/05_video_doc" \
  --permascroll "${PERMA}" \
  --import "tests/samples/sample_video_seekable.mp4" \
  --export-osmic --headless

# 06_embedded_media_page
${XUZZ} "${BASE_DIR}/multimedia/06_embedded_media_page" \
  --permascroll "${PERMA}" \
  --import "${SOURCES_DIR}/embedded_media_page_p1.txt" \
  --insert-text "0:append:tests/samples/sample_audio.wav" \
  --import-break "${SOURCES_DIR}/embedded_media_page_p2.txt" \
  --insert-text "0:append:tests/samples/sample_video_seekable.mp4" \
  --import-break "${SOURCES_DIR}/embedded_media_page_p3.txt" \
  --insert-text "0:append:tests/samples/sample_image.png" \
  --export-osmic --headless

# 07_audio_transclusion
${XUZZ} "${BASE_DIR}/multimedia/07_audio_transclusion" \
  --permascroll "${PERMA}" \
  --import "tests/samples/sample_audio.wav" \
  --import-branch "${SOURCES_DIR}/audio_transclusion_b_prefix.txt" \
  --transclude "0:20000:30000,1:append" \
  --insert-text "1:append:${SOURCES_DIR}/audio_transclusion_b_suffix.txt" \
  --export-osmic --headless

# 08_video_transclusion
${XUZZ} "${BASE_DIR}/multimedia/08_video_transclusion" \
  --permascroll "${PERMA}" \
  --import "tests/samples/sample_video_seekable.mp4" \
  --import-branch "${SOURCES_DIR}/video_transclusion_b_prefix.txt" \
  --transclude "0:50:200,1:append" \
  --insert-text "1:append:${SOURCES_DIR}/video_transclusion_b_suffix.txt" \
  --export-osmic --headless

# 09_image_transclusion
${XUZZ} "${BASE_DIR}/multimedia/09_image_transclusion" \
  --permascroll "${PERMA}" \
  --import "tests/samples/sample_image.png" \
  --import-branch "${SOURCES_DIR}/image_transclusion_b_prefix.txt" \
  --transclude "0:20:100,1:append" \
  --insert-text "1:append:${SOURCES_DIR}/image_transclusion_b_suffix.txt" \
  --export-osmic --headless

# 10_svg_static_image
${XUZZ} "${BASE_DIR}/multimedia/10_svg_static_image" \
  --permascroll "${PERMA}" \
  --import "tests/samples/sample_image.svg" \
  --import-branch "${SOURCES_DIR}/mixed_text_svg.txt" \
  --transclude "0:0:428,1:append" \
  --export-osmic --headless

# -----------------------------------------------------------------------------
# 3. Complex Beams Topologies
# -----------------------------------------------------------------------------
echo "--> Creating Beams sample stores..."

# 01_one_to_many
${XUZZ} "${BASE_DIR}/beams/01_one_to_many" \
  --permascroll "${PERMA}" \
  --import "${SOURCES_DIR}/hypertext_theses_doc_a.txt" \
  --import-branch "${SOURCES_DIR}/supporting_evidence_doc_b.txt" \
  --link "0@Complex ideas synthesize insights:50,1@Observation Alpha:40+1@Observation Beta:40+1@Observation Gamma:40:quotation:author:synthesizer" \
  --export-osmic --headless

# 02_many_to_many
${XUZZ} "${BASE_DIR}/beams/02_many_to_many" \
  --permascroll "${PERMA}" \
  --import "${SOURCES_DIR}/hypertext_theses_doc_a.txt" \
  --import-branch "${SOURCES_DIR}/supporting_evidence_doc_b.txt" \
  --link "0@Thesis 1:40+0@Thesis 2:40,1@Observation Alpha:40+1@Observation Beta:40:disagreement:author:dialectic_analyst" \
  --export-osmic --headless

# 03_multi_span_stacked
${XUZZ} "${BASE_DIR}/beams/03_multi_span_stacked" \
  --permascroll "${PERMA}" \
  --import "${SOURCES_DIR}/hypertext_theses_doc_a.txt" \
  --import-branch "${SOURCES_DIR}/supporting_evidence_doc_b.txt" \
  --link "0@Thesis 1:35+0@Thesis 2:35,1@Observation Alpha:35+1@Observation Gamma:35:comment:author:multi_envelope" \
  --link "0@Thesis 1:35,1@Observation Alpha:35:comment:author:upper_focus" \
  --link "0@Thesis 2:35,1@Observation Gamma:35:comment:author:lower_focus" \
  --export-osmic --headless

# -----------------------------------------------------------------------------
# 4. Xuzz convergence
# -----------------------------------------------------------------------------
echo "--> Creating Xuzz convergence sample store..."

${XUZZ} "${XUZZ_BASE_DIR}/slice_then_xanadoc" \
  --permascroll "${XUZZ_PERMA}" \
  --structure-script "${XUZZ_BASE_DIR}/sources/slice_then_xanadoc.xuzz" \
  --export-osmic --headless

echo "==> All sample Xanadocs successfully created by xuzz application!"
