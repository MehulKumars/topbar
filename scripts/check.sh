#!/usr/bin/env bash
# The one check: TopBar builds. GitHub and the push guard run exactly this.
# TopBar is a Windows program, so it can only be built on Windows. Elsewhere GitHub is the first to try it.
set -euo pipefail
cd "$(dirname "$0")/.."
# Lint the workflows and shell scripts where the tools are installed.
if command -v actionlint >/dev/null; then actionlint; fi
if command -v shellcheck >/dev/null; then shellcheck scripts/check.sh .githooks/pre-push; fi
case "$(uname -s)" in
  MINGW* | MSYS* | CYGWIN*) MSYS_NO_PATHCONV=1 cmd /c build.cmd ;;
  *) echo "Not built: this needs Windows. GitHub builds it on the pull request, so read the result there before merging." ;;
esac
