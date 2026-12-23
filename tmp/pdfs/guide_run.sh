set -e
~/.cache/codex-runtimes/codex-primary-runtime/dependencies/python/bin/python3 tmp/pdfs/ac4g_guide.py
pdftoppm -singlefile -scale-to 1400 -png output/pdf/AC4G-01-Laser-Position.pdf tmp/pdfs/ac4g-proof
