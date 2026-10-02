# lattice-render

`lattice-render` is the platform independent render command library for the
LatticeDesktop project family. It provides an installed, versioned C API for
building validated command lists that graphics backends can consume. It has no
Vulkan, Wayland, window-system, or audio dependency.

The first API version supports clear-color, rectangle, text, and spectrum-bar
commands. Command lists own copies of emitted text and spectrum data. Data
returned by `lattice_render_command_list_get()` stays valid until the list is
changed or destroyed.

Commands also carry a generic numeric `target_id` and an uninterpreted
`user_tag`. The library stores these values without assigning window-system or
graphics-backend meaning to them; it does not own or dereference `user_tag`.
The C++ header provides a small RAII
`lattice::render::CommandList` wrapper over the same C ABI.

## Build and install

```sh
meson setup builddir --prefix=/usr/local
meson compile -C builddir
meson install -C builddir
```

Installation provides `liblattice-render.so`,
`include/lattice/render/render.h`, and the `lattice-render` pkg-config module.
Consumers can find the dependency with Meson:

```meson
render_dep = dependency('lattice-render', version: '>= 0.1.0')
```

## API lifecycle

Initialize a command with `struct_size = sizeof(command)` and a command type
from `lattice_render_command_type_v1`. Then create a list, emit commands, read
them by index, and destroy the list. `emit()` copies string and spectrum data;
the input buffers only need to remain valid for the duration of the call.

The exported ABI is identified by `LATTICE_RENDER_ABI_VERSION`. Public
functions and command structures use the `_v1` suffix where their layout is
part of the ABI. The library uses a shared object ABI version and explicit
symbol visibility.

## Current limits and UI direction

The command list is not internally synchronized; callers must serialize
mutation and reading. This is a scene-command foundation, not a complete
display-list or UI contract. Before broad use by `lattice-ui`, add explicit
coordinate and scale semantics, per-target frame transactions, generic
image-resource commands, and a text layout/shaping boundary. Keep window-system
and GPU resource handles out of this library so other rendering backends and
headless consumers can use it.
