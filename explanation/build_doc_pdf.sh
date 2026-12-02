#!/bin/bash
# Rebuilds development_process.pdf from development_process.tex.
# The document embeds c4_model.pdf; if that is missing it is built first.
#
# Needs pdflatex (texlive-latex-extra, texlive-pictures). Auxiliary files go to a temp dir.
set -e
cd "$(dirname "$0")"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

[ -f c4_model.pdf ] || ./build_c4_pdf.sh

for _ in 1 2; do   # twice, for the table of contents and figure references
    pdflatex -interaction=nonstopmode -halt-on-error -output-directory="$WORK" development_process.tex > "$WORK/latex.log" \
        || { tail -30 "$WORK/latex.log"; exit 1; }
done
cp "$WORK/development_process.pdf" .
echo "Wrote $(pwd)/development_process.pdf"
