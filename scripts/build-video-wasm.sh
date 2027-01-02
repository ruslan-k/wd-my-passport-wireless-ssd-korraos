#!/bin/sh
# Build minimal LGPL FFmpeg 6.1.5 standalone WebAssembly decoder for legacy
# browser-unsupported video codecs (MPEG-4 Part 2 / XviD / DivX, MPEG-1/2, H.263, MJPEG).
# Output: webui/video/legacy-dec.wasm
set -eu

REPO_DIR="$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)"
FFMPEG_TAR="${FFMPEG_TAR:-/home/ruslan/.cache/korraos-build/dl/ffmpeg/ffmpeg-6.1.5.tar.xz}"
OUT_DIR="${REPO_DIR}/webui/video"
WORK_DIR="${WORK_DIR:-/tmp/korra-wasm-build}"
IMAGE="${EMSDK_IMAGE:-docker.io/emscripten/emsdk:3.1.74}"

DECODERS="${DECODERS:-mpeg4,mpeg2video,mpeg1video,h263,mjpeg,vc1,wmv3}"

if [ ! -f "$FFMPEG_TAR" ]; then
    echo "ERROR: FFmpeg tarball not found: $FFMPEG_TAR" >&2
    exit 1
fi
mkdir -p "$OUT_DIR" "$WORK_DIR"

podman run --rm \
    -v "${FFMPEG_TAR}:/in/ffmpeg.tar.xz:ro,Z" \
    -v "${REPO_DIR}/src/korra-video-wasm:/in/src:ro,Z" \
    -v "${OUT_DIR}:/out:Z" \
    -e "DECODERS=${DECODERS}" \
    "$IMAGE" \
    sh -eu -c '
        mkdir -p /tmp/ff && tar -xf /in/ffmpeg.tar.xz -C /tmp/ff --strip-components=1
        cd /tmp/ff
        DEC_FLAGS=""
        OLD_IFS="$IFS"; IFS=','
        for d in $DECODERS; do
            [ -n "$d" ] && DEC_FLAGS="$DEC_FLAGS --enable-decoder=$d"
        done
        IFS="$OLD_IFS"
        emconfigure ./configure \
            --target-os=none \
            --arch=generic \
            --enable-cross-compile \
            --cc=emcc --cxx=em++ --ar=emar --ranlib=emranlib --nm=llvm-nm \
            --extra-cflags="-Oz -msimd128 -flto -D__STDC_CONSTANT_MACROS" \
            --extra-ldflags="-Oz -msimd128 -flto" \
            --disable-everything \
            --enable-avcodec \
            --enable-avutil \
            --enable-small \
            --disable-inline-asm \
            --disable-stripping \
            --disable-programs \
            --disable-doc \
            --disable-debug \
            --disable-network \
            --disable-pthreads \
            --disable-autodetect \
            --disable-avdevice \
            --disable-avformat \
            --disable-avfilter \
            --disable-swscale \
            --disable-swresample \
            $DEC_FLAGS
        emmake make -j"$(nproc)" libavcodec/libavcodec.a libavutil/libavutil.a
        echo "=== libavcodec/codec_list.c ==="
        cat libavcodec/codec_list.c
        OLD_IFS="$IFS"; IFS=','
        for d in $DECODERS; do
            [ -n "$d" ] || continue
            grep -q "ff_${d}_decoder" libavcodec/codec_list.c || { echo "ERROR: missing decoder ff_${d}_decoder in codec_list.c" >&2; exit 1; }
        done
        IFS="$OLD_IFS"
        EXTRA_DEFS=""
        case ",$DECODERS," in *,h263,*) EXTRA_DEFS="$EXTRA_DEFS -DCONFIG_H263_DECODER=1" ;; esac
        case ",$DECODERS," in *,mjpeg,*) EXTRA_DEFS="$EXTRA_DEFS -DCONFIG_MJPEG_DECODER=1" ;; esac
        case ",$DECODERS," in *,vc1,*) EXTRA_DEFS="$EXTRA_DEFS -DCONFIG_VC1_DECODER=1" ;; esac
        case ",$DECODERS," in *,wmv3,*) EXTRA_DEFS="$EXTRA_DEFS -DCONFIG_WMV3_DECODER=1" ;; esac
        emcc -Oz -msimd128 -flto -I/tmp/ff $EXTRA_DEFS /in/src/legacy_dec.c \
            libavcodec/libavcodec.a libavutil/libavutil.a \
            -sSTANDALONE_WASM=1 --no-entry \
            -sASSERTIONS=0 \
            -Wl,--strip-all \
            -sALLOW_MEMORY_GROWTH=1 \
            -sINITIAL_MEMORY=16777216 \
            -sMAXIMUM_MEMORY=134217728 \
            -sSTACK_SIZE=2097152 \
            -sEXPORTED_FUNCTIONS="[\"_ld_alloc\",\"_ld_free\",\"_ld_open\",\"_ld_decode\",\"_ld_receive_next\",\"_ld_drain\",\"_ld_flush\",\"_ld_close\",\"_ld_width\",\"_ld_height\",\"_ld_pts_ms\",\"_ld_stride_y\",\"_ld_stride_u\",\"_ld_stride_v\",\"_ld_plane_y\",\"_ld_plane_u\",\"_ld_plane_v\",\"_ld_pix_fmt\"]" \
            -o /out/legacy-dec.wasm
        chmod 644 /out/legacy-dec.wasm
        ls -lh /out/legacy-dec.wasm
    '
