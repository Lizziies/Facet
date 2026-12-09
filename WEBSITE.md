# Facet website
The source of truth is `docs/` on the `main` branch. The current website is the Signature edition from the manual Cloudflare deployment.

## For Claude Code, Codex, Antigravity and other contributors
- Read `docs/index.html` and the client README before editing.
- Change only website files for website tasks; keep client binaries, source code and release workflows unchanged unless explicitly requested.
- Keep the original SVG branding and embedded crystal image. English copy, compact dark layout, no fabricated in-game screenshots or performance statistics.
- The playground is a web illustration, not the actual in-game menu. Base future UI previews on real client source and screenshots, and label simulations.
- Keep the official release API at https://api.github.com/repos/Lizziies/Facet/releases/latest and link to https://github.com/Lizziies/Facet/releases/latest when unavailable.
- Check responsive layout, keyboard access and release error handling before committing.
- Do not embed credentials or personal identifiers in website files. Never commit API tokens.
- Push changes to a branch and merge into main, or commit directly to main when authorized. Cloudflare Git integration should deploy main automatically once connected.

## Cloudflare Pages setup
Repository: Lizziies/Facet. Production branch: main. Framework preset: None. Build command: leave blank. Root directory: repository root. Build output directory: docs. No environment secrets required. Limit build watch paths to docs/** if available.
Use a neutral project name if available, keep the old Worker until the new site's deployment is verified.
New client releases are detected by the site via the public GitHub API; they do not require a separate website commit.
