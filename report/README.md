# The report

[komvos-report.pdf](komvos-report.pdf) describes the solver and measures it. The text is
in `template.html`. Scripts fill in every number, table and figure, and stop if a claim
in the text no longer matches the data.

```sh
# 1. Build. Emscripten, Node.js and Google Chrome are needed, as for the site.
cmake -S solver -B build-release -DCMAKE_BUILD_TYPE=Release -DKOMVOS_SANITIZE=OFF
cmake --build build-release -j --target komvos komvos_bench komvos_experiments
cd web && npm install && npm run build && cd ..
cmake --build build-wasm --target komvos_bench

# 2. Measure. Each script saves its results in report/data or report/pictures.
python3 report/experiments.py            # step size, Newton's method: the same on any computer
python3 report/experiments.py --random   # random circuits; needs ngspice
python3 report/measure.py                # speed: half a minute; saves nothing if the computer is too busy
node report/pictures.mjs                 # pictures of the site, and the demo in the README

# 3. Make the PDF from the saved results.
python3 report/build.py
```

The accuracy tables come from `validation/results*.md`. See the main README to remake them.
