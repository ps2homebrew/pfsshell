#!/bin/bash
rm -rf external/dokany/dokan_fuse/build
mkdir external/dokany/dokan_fuse/build
cmake -G 'Ninja' -Sexternal/dokany/dokan_fuse -Bexternal/dokany/dokan_fuse/build -DCMAKE_SHARED_LINKER_FLAGS="-static -static-libgcc -static-libstdc++" -DCMAKE_INSTALL_PREFIX='./build' -DCMAKE_POLICY_VERSION_MINIMUM=3.5
cmake --build external/dokany/dokan_fuse/build
cp -f external/dokany/dokan_fuse/build/libdokanfuse*.dll build/
