<!-- This is an unofficial fork of laf that adds a native Wayland
     backend (os/wayland) for Aseprite's Wayland fork
     (https://github.com/tmathews/aseprite). Changes not related to
     Wayland/Vulkan belong in the official laf: https://github.com/aseprite/laf -->

## What and why

<!-- What does this change, and which issue of tmathews/aseprite does it fix? -->

## How it was tested

- Compositor(s):
- GPU and Skia build (with Vulkan or without):
- [ ] The Wayland GUI tests of the aseprite fork pass with this laf
      (`tests/wayland/run.sh -a build/bin/aseprite`), or explain why not

## Checklist

- [ ] Small, focused commits with the `[wayland]`/`[skia]`/... prefix.
- [ ] Non-obvious changes are explained in the aseprite fork's
      `docs/wayland/` notes (a PR there can update them).
- [ ] AI disclosure: this change was / wasn't written with an AI
      assistant (either is fine here, just say which, and mark
      AI-assisted commits with a `Co-Authored-By:` trailer).

I agree that my contributions are licensed under the MIT License.
You can find a copy of this license at https://opensource.org/licenses/MIT
