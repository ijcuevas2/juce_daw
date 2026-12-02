#!/bin/bash
# Rebuilds c4_model.pdf from c4_model.puml (one page per C4 level).
#
# Needs java and rsvg-convert (librsvg2-bin). PlantUML is found in this order:
#   $PLANTUML_JAR, a `plantuml` command on the PATH, or ~/.cache/plantuml/plantuml.jar
#   (downloaded there from the official GitHub releases on first use).
set -e
cd "$(dirname "$0")"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

if [ -n "$PLANTUML_JAR" ]; then
    PLANTUML=(java -jar "$PLANTUML_JAR")
elif command -v plantuml > /dev/null; then
    PLANTUML=(plantuml)
else
    JAR="$HOME/.cache/plantuml/plantuml.jar"
    if [ ! -f "$JAR" ]; then
        echo "Downloading plantuml.jar to $JAR..."
        mkdir -p "$(dirname "$JAR")"
        curl -fsSL -o "$JAR.part" https://github.com/plantuml/plantuml/releases/latest/download/plantuml.jar
        mv "$JAR.part" "$JAR"
    fi
    PLANTUML=(java -jar "$JAR")
fi

# PlantUML's own PDF output needs extra libraries, so go through SVG.
"${PLANTUML[@]}" -tsvg -o "$WORK" c4_model.puml
rsvg-convert -f pdf -o c4_model.pdf \
    "$WORK/JuceDAW-C4-1-Context.svg" "$WORK/JuceDAW-C4-2-Container.svg" "$WORK/JuceDAW-C4-3-Component.svg"
echo "Wrote $(pwd)/c4_model.pdf"
