# libmpeghdec
This filter decodes MPEG-H 3D Audio (mha1 and mhm1 tracks in MP4) with the Fraunhofer MPEG-H decoder and renders channels, objects and HOA to stereo. Loudness is normalised to -24 LKFS, as the reference decoder does.

The filter takes the pid that `isobmff` extracts (`GF_CODECID_MHAS` for mhm1,
`GF_CODECID_MPHA` for mha1 with its mhaC configuration) and outputs 16-bit PCM
rendered to the loudspeaker layout given by `cicp_idx` (default 2, stereo).
It is adapted from GPAC's `dec_mpeghdec.c`.

Licensing: the filter sources are LGPL-2.1-or-later, the Fraunhofer FDK MPEG-H
Software is under its own licence, which grants no patent rights. See
[LICENCE](LICENCE).

## Requirements

[CMake](https://cmake.org/) is used as a build system. To install it, follow
[Debian build instructions](developing_in_debian.md).

[Emscripten SDK](https://emscripten.org/) is required for building
WebAssembly artifacts. To install it, follow the
[Download and Install](https://emscripten.org/docs/getting_started/downloads.html)
guide:

```bash
cd $OPT

# Get the emsdk repo.
git clone https://github.com/emscripten-core/emsdk.git

# Enter that directory.
cd emsdk

# Download and install the latest SDK tools.
./emsdk install latest

# Make the "latest" SDK "active" for the current user. (writes ~/.emscripten file)
./emsdk activate latest
```

## Building the accessor

```bash
# Setup EMSDK and other environment variables. In practice EMSDK is set to be
# $OPT/emsdk.
source $OPT/emsdk/emsdk_env.sh

# Assuming you are in the root level of the cloned repo :
emcmake cmake .
emmake make
```

Once built, you can use and distribute libmpeghdec_1.wasm with your universal tags.

## Documentation

For more details, please visit our documentation at https://bevara.com/documentation/develop/.
