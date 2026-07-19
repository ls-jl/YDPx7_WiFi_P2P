#!/bin/sh
set -eu

SERVER="${PENMESH_BUILD_SERVER:-pve@192.168.100.118}"
REMOTE_ROOT="${PENMESH_REMOTE_ROOT:-/home/pve}"
TOOLCHAIN_ARCHIVE="tools/aarch64--glibc--stable-2018.11-1.tar.bz2"

echo "This script expects SSH key authentication for ${SERVER}."
COPYFILE_DISABLE=1 tar -czf /tmp/penmesh-jsapi.tgz jsapi
scp /tmp/penmesh-jsapi.tgz "${SERVER}:${REMOTE_ROOT}/penmesh-jsapi.tgz"
ssh "${SERVER}" "rm -rf ${REMOTE_ROOT}/penmesh-src ${REMOTE_ROOT}/penmesh-build && mkdir ${REMOTE_ROOT}/penmesh-src && tar -xzf ${REMOTE_ROOT}/penmesh-jsapi.tgz -C ${REMOTE_ROOT}/penmesh-src && cmake -S ${REMOTE_ROOT}/penmesh-src/jsapi -B ${REMOTE_ROOT}/penmesh-build -DCMAKE_SYSTEM_NAME=Linux -DCROSS_TOOLCHAIN_PREFIX=${REMOTE_ROOT}/penmesh-toolchain/bin/aarch64-linux- -DBUILD_TESTING=OFF -DCMAKE_BUILD_TYPE=Release && cmake --build ${REMOTE_ROOT}/penmesh-build -j4"
mkdir -p assets/penmesh libs/arm64-orange libs
scp "${SERVER}:${REMOTE_ROOT}/penmesh-build/penmeshd" assets/penmesh/penmeshd
scp "${SERVER}:${REMOTE_ROOT}/penmesh-build/penmeshctl" assets/penmesh/penmeshctl
scp "${SERVER}:${REMOTE_ROOT}/penmesh-build/libjsapi_penmesh.so" libs/arm64-orange/libjsapi_penmesh.so
cp libs/arm64-orange/libjsapi_penmesh.so libs/libjsapi_penmesh_8001781867143089.so
chmod 755 assets/penmesh/penmeshd assets/penmesh/penmeshctl
