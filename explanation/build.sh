#!/bin/bash
# Rebuilds both PDFs: the C4 diagrams first (the document embeds them), then the document.
#   build_c4_pdf.sh   c4_model.puml           -> c4_model.pdf
#   build_doc_pdf.sh  development_process.tex -> development_process.pdf
set -e
cd "$(dirname "$0")"
./build_c4_pdf.sh
./build_doc_pdf.sh
