# WINSOC: Windows 11 en la Samsung Galaxy Tab A8 (SM-X200)

*[In English](README.md)*

Windows 11 ARM64 corriendo directo sobre la tablet, sin máquina virtual y sin microSD. Unisoc T618, 4 GB de RAM.

<p align="center">
  <img src="https://raw.githubusercontent.com/Lorito777/winsoc/main/imagenes/unisoc_t618.jpg" alt="Administrador de tareas con el Unisoc T618"><br>
  <sub>Windows 11 en la tablet, con el Unisoc T618</sub>
</p>

> **Lee esto antes de tocar nada**
> - Instalar WINSOC **borra tus datos y Android**. Puedes volver a Android con el firmware oficial.
> - Desbloquear el bootloader anula la garantía y **Knox no se recupera nunca**, ni volviendo a Android.
> - Windows queda en **modo de prueba**: acepta drivers firmados con certificados de prueba, así que está menos protegido. Algunos juegos con antitrampas y apps de bancos pueden no abrir.
> - Es un proyecto de aficionados. **Lo usas bajo tu propio riesgo**: no respondemos por tablets, baterías ni datos.
> - No dejes la tablet cargando sin vigilancia, sobre todo si la batería está vieja o inflada.

## Descarga

WINSOC v1.2: https://github.com/Lorito777/winsoc

¿Ya tienes la 1.0 o la 1.1? **Esta versión se instala desde cero**: [guarda tus archivos primero](GUIA.md#si-ya-tienes-winsoc).

## ¿Sirve en mi tablet?

| Modelo | ¿Sirve? |
|---|---|
| SM-X200 (WiFi), 4 GB de RAM | **Sí**, con táctil Himax o Focaltech (se detecta solo) |
| SM-X200 con táctil Novatek | Todavía no. El taller avisa antes de borrar nada |
| SM-X200, 3 GB de RAM | No. El instalador la rechaza |
| SM-X205 (con SIM) | No. El instalador la rechaza |
| Otras Tab A8 | No |

Firmware probado: **X200XXS6DYG6** (Android 14).

## Qué funciona

| | |
|---|---|
| Pantalla, brillo y táctil de 10 dedos | Sí |
| GPU Mali-G52: escritorio y Direct3D 10.1 | Sí |
| WiFi 2,4 GHz (WPA2) y Bluetooth | Sí |
| Parlantes | Sí |
| USB: mouse, teclado, memorias y discos, hubs, micrófono USB, mando de Xbox 360 con cable, Arduino, celulares | Sí |
| Capturadora HDMI con OBS | Sí, a 720p |
| Audífonos y parlantes USB | Sí, conectados directo. Por un hub se entrecortan |
| Giro automático | Sí. Puede no andar si prendiste la tablet con el cargador puesto |
| Batería, carga y pausa por temperatura | Sí |
| Carga rápida por USB PD (9 V, unos 14 W) | Sí. Probada con un cargador Samsung de 25 W |
| Avisos antes de que el USB se quede sin energía | Sí |
| Menú de arranque | Sí |
| Carga con la tablet apagada, con porcentaje | Sí |
| microSD | Sí, solo lectura; se mete con la tablet apagada |
| Video por hardware H.264 y VP9 hasta 1080p | Sí, en Edge |
| Video AV1 y 4K | A medias, lo hace la CPU, puede ir lento |
| Micrófono propio, entrada de audífonos, cámaras, GPS | No |
| Usar el USB y cargar al mismo tiempo | No |
| Suspender e hibernar | No |

<p align="center">
  <img src="https://raw.githubusercontent.com/Lorito777/winsoc/main/imagenes/usb_teclado_y_ssd.jpg" alt="La tablet con un hub, un teclado y un SSD conectados"><br>
  <sub>31/12/26 - OTG funcionando</sub>
</p>

<p align="center">
  <img src="https://raw.githubusercontent.com/Lorito777/winsoc/main/imagenes/portero_de_energia.jpg" alt="Aviso del Portero de energía"><br>
  <sub>Portero de energía</sub>
</p>

**¿Por qué un portero?** Lo que conectas al USB vive de la batería de la tablet. Si la batería está floja, un disco o una capturadora pueden apagarla de golpe. Para evitarlo, el driver corta el USB a tiempo. El Portero de energía cuida esa puerta: mira el voltaje cada pocos segundos y te avisa antes del corte, para que alcances a guardar.

La CPU trabaja a la velocidad que deja el bootloader, entre 1,2 y 1,5 GHz. Es a propósito: **este proyecto no toca los reguladores, voltajes ni frecuencias del procesador.**

## Instalar

Sigue la **[guía paso a paso](GUIA.md)**.

## Código fuente

| Dónde | Qué |
|---|---|
| [`fuentes/`](https://github.com/Lorito777/winsoc/tree/main/fuentes) | UEFI, drivers de Windows, programa del WiFi, taller y herramientas |
| [vsp-del-diablo](https://github.com/Lorito777/vsp-del-diablo/tree/pulido-22dic) | Driver de la GPU (GPL-2.0), parches de Mesa y decodificador de video |

Licencia: [GPL-2.0](LICENSE) para el código propio. Lo que parte de otros proyectos conserva la suya: microSD y pantalla básica (MS-PL) y UEFI (BSD-2-Clause-Patent).

## Qué NO hay en este repositorio

Nada de firmware ni datos de Samsung. Lo que hace falta sale de dos sitios:
- del **firmware oficial que descarga cada quien**, con el que un programa arma el archivo de Odin;
- de **tu propia tablet**, que copia sus archivos de WiFi, sonido y táctil durante la instalación.

Tampoco verás un `vbmeta` modificado. En esta tablet eso causa un bucle de arranque.

## Cómo se hizo

La historia completa, con los errores incluidos, está en **[HISTORIA.md](HISTORIA.md)**.

## Créditos

- **[gahingwoo/wddm-mali](https://github.com/gahingwoo/wddm-mali)** (GPL-2.0): el driver de la GPU nace de ahí. Sin ese trabajo no habría Direct3D.
- **[Mesa](https://mesa3d.org)** (MIT): Panfrost y el lado que dibuja.
- **[TianoCore edk2](https://github.com/tianocore/edk2)** (BSD-2-Clause-Patent): la base de la UEFI.
- **Kernel de Samsung para la SM-X200** (GPL-2.0): la documentación más honesta que existe de este hardware.
- **Ejemplos de drivers de Microsoft** (MS-PL): base de los de pantalla básica y microSD.
- **[libvpx](https://chromium.googlesource.com/webm/libvpx)** y **FFmpeg**: referencia para comprobar el video cuadro por cuadro.
- **BusyBox** (GPL-2.0): el sistema mínimo del taller de instalación.
- **[Tabler Icons](https://tabler.io/icons)** y **[Phosphor Icons](https://phosphoricons.com)** (MIT): los iconos de los avisos de energía.

Hecho con ayuda de Claude, de Anthropic.

No está afiliado a Samsung, Microsoft, Unisoc ni Arm. Windows necesita su propia licencia.
