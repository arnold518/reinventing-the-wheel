# Local documentation and visualizer preview

The system service `mkdocs@reinventing-the-wheel` serves the documentation and
the built WebAssembly visualizer on <http://localhost:8880> from this checkout
(Caddy publishes MkDocs, which listens on `127.0.0.1:18880`). It is defined in
`/srv/workspace/services`; see the README there for installing it. The
simulator package is the one that `tools/build-pages.sh` builds in
`~/build/reinventing-the-wheel/wasm/pages/simulator`, selected by
`extra.preview_simulator_dir` in `mkdocs.preview.yml`; the public recording
assets come from `site-docs`. The preview copies that package, reads its
verified example rows from the same directory and reloads when it changes.
Run `tools/build-pages.sh` again after a code change.

## When the preview does not answer

- MkDocs builds the complete site before it starts listening, so the port
  opens some time after the service becomes `active`. Check HTTP on `/`,
  `/simulator/`, `/system/`, and a game recording and its layout.
- If HTTP hangs while the service stays active, look in its journal
  (`journalctl -u mkdocs@reinventing-the-wheel`) for a failed live rebuild. A
  strict build failure can leave the server waiting indefinitely.
- A missing simulator-example key usually means that the simulator package is
  older than the pages: run `tools/build-pages.sh`.
- Restart the service after changing a hook in `tools/mkdocs_*.py` or the
  configuration.
- Large tick recordings are hardlinked by `tools/mkdocs_recordings.py` when the
  temporary site is on the same filesystem as the checkout, and copied
  otherwise, which takes more space and time.

The [October 26 recovery record](../records/2026-10-26-preview-memory-recovery.md)
has the measured failure behind these checks, on the user service used then.
