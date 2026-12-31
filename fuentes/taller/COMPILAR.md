# Código del taller de instalación

El taller es un Linux mínimo que va en la partición `recovery`. Esta carpeta trae lo necesario para volver a compilar sus piezas (GPL-2.0).

| Archivo | Qué es |
|---|---|
| `kernel.patch` | cambios sobre el kernel de Samsung |
| `kernel.config` | configuración exacta, sacada del propio `taller_kernel` |
| `init` | el programa que revisa la tablet y la presta al PC |
| `busybox.config` | configuración de BusyBox |
| `pantalla.c`, `font.h` | escriben en la pantalla |
| `lpfind.c` | busca la partición `vendor` para copiar los archivos de chips |

## Kernel

1. Baja de [opensource.samsung.com](https://opensource.samsung.com) el código de **SM-X200, Android 14, versión X200XXS6DYG6**. Es Linux 4.14.199.
2. Descomprime `Kernel.tar.gz` y copia encima el parche de Samsung `X200XXS6DYG6_kernel.tar.gz`.
3. Aplica `patch -p1 < kernel.patch`.
4. En `scripts/dtc/Makefile` cambia `HOSTLDLIBS_dtc` por `HOSTLOADLIBES_dtc`. Sin eso, `dtc` no enlaza `libyaml`.
5. Con clang 14 y lld 14:

```sh
export BSP_BUILD_FAMILY=sharkl5Pro BSP_BUILD_ANDROID_OS=y
export DTC_OVERLAY_TEST_EXT=$(pwd)/tools/mkdtimg/ufdt_apply_overlay
export DTC_OVERLAY_VTS_EXT=$(pwd)/tools/mkdtimg/ufdt_verify_overlay_host
export KCFLAGS="-Wno-unused-but-set-variable -Wno-align-mismatch -Wno-bitwise-instead-of-logical -Wno-strict-prototypes -Wno-void-pointer-to-int-cast"
M="make O=out ARCH=arm64 BSP_BUILD_DT_OVERLAY=y CC=clang LD=ld.lld CLANG_TRIPLE=aarch64-linux-gnu- CROSS_COMPILE=aarch64-linux-gnu-"
mkdir -p out && cp kernel.config out/.config
$M olddefconfig && $M -j$(nproc) Image
```

El resultado es `out/arch/arm64/boot/Image`, o sea `piezas/taller_kernel`.

## Ramdisk

- BusyBox 1.37.0, estático, para ARM64.
- `aarch64-linux-gnu-gcc -static -O2 -o pantalla pantalla.c`, y lo mismo con `lpfind.c`.
- `init` en la raíz, los programas en `/bin`, y todo empacado con `cpio -H newc | gzip`.
- `taller_ramdisk_en.gz` es el mismo, con un archivo vacío llamado `ingles` en la raíz: con él, los mensajes salen en inglés.
