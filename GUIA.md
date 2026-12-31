# Guía de instalación

*[In English](GUIDE.md)*

> **La 1.2 se instala desde cero y borra lo que haya en la tablet.** Si ya tienes WINSOC, [lee esto primero](#si-ya-tienes-winsoc).

Tiempo: unas 2 horas, casi todo esperando. Lee la guía completa una vez antes de empezar.

## Antes de empezar

**Necesitas:**
- Una **SM-X200 de 4 GB**. Míralo en Ajustes > Acerca de la tablet y Cuidado del dispositivo > Memoria.
- Un PC con Windows 10 u 11 y unos **25 GB libres**.
- Un **cable USB de datos**, conectado directo al PC, sin hub.
- La batería en **50 % o más**.

**Descarga:**
1. El **[zip de WINSOC](https://github.com/Lorito777/winsoc/releases/latest)**. Descomprímelo completo, por ejemplo en `C:\WINSOC`.
2. El **firmware oficial de la SM-X200**, desde **[SamFW](https://samfw.com/firmware/SM-X200)**: escoge tu región y baja la versión `X200XXS6DYG6`. Nosotros probamos el de Colombia (**[COO](https://samfw.com/firmware/SM-X200/COO)**), pero no tiene que ser esa región: lo que importa es la versión. El de China (`X200ZCS...`) es distinto y no está probado. Descomprime el zip. Guárdalo: también sirve para volver a Android. Si SamFW está caído, [Bifrost](https://github.com/zacharee/Bifrost) lo baja de los servidores de Samsung.
3. Los **[drivers USB de Samsung](https://developer.samsung.com/galaxy/others/android-usb-driver-for-windows)**, de Samsung, y **Odin** para Windows. No hace falta una versión especial ni modificada. Samsung nunca publicó Odin, así que no hay página oficial: bájalo de un sitio en el que confíes.
4. La **[ISO de Windows 11 para ARM64](https://www.microsoft.com/software-download/windows11arm64)**, de Microsoft. Ojo: la normal (x64) no sirve.

**Haz copia de todo** lo que tengas en la tablet. Se va a borrar.

---

## Paso 1. Desbloquear el bootloader

> Borra la tablet y quema Knox para siempre.

1. Ajustes > Acerca de la tablet > Información de software: toca **7 veces** "Número de compilación".
2. Ajustes > Opciones de desarrollador: activa **Desbloqueo de OEM**. Si no aparece, conéctala a internet y revisa otra vez después de unos días.
3. Apaga la tablet. Mantén **Vol+ y Vol-** a la vez y conecta el cable al PC.
4. En la pantalla de aviso, **mantén Vol+** hasta que pregunte, y confirma el desbloqueo.
5. Cuando arranque Android, vuelve a Opciones de desarrollador y confirma que **Desbloqueo de OEM** sigue activado.

Desde ahora verás un aviso al prender. Es normal.

**Nunca vuelvas a bloquear el bootloader mientras tengas WINSOC.** La tablet puede quedar inservible.

## Paso 2. Dejar el firmware probado

Si Ajustes > Información de software ya dice `X200XXS6DYG6`, pasa al paso 3.

Si dice otra versión, ponle el firmware oficial con Odin: **BL**, **AP** y **CSC**, cada uno en su casilla. Samsung no deja bajar a versiones de seguridad más viejas, así que si Odin lo rechaza, no insistas: tu versión todavía no está probada.

## Paso 3. Armar el archivo de WINSOC

1. Abre la carpeta `1_odin`.
2. Abre otra ventana (**Win + E**) en la carpeta donde descomprimiste el firmware y ponlas lado a lado.
3. Arrastra el archivo grande (unos 9 GB) que empieza por **`AP_X200`** y suéltalo **encima de `ARMAR_ARCHIVO_ODIN.bat`**, no en la parte vacía. No hay que escribir nada. Si Windows empieza a copiar el archivo, cancela y repite.
4. Escribe **1** para español o **2** para inglés. Ese idioma queda en el menú, el instalador y los programas de la tablet.
5. Debe decir **"Version conocida"** y **"LISTO"**. Aparece `WINSOC_AP.tar`.

Si dice "NO SE PUDO", lee el motivo que sale ahí mismo. No sigas sin ese archivo.

## Paso 4. Flashear

1. Apaga la tablet. **Vol+ y Vol-**, conecta el cable y luego **Vol+** para continuar: modo descarga.
2. Abre Odin y pon `WINSOC_AP.tar` en **AP** (no el `AP_X200...` de 9 GB). **BL, CP, CSC y USERDATA quedan vacías.**
3. En Options deja marcados **solo Auto Reboot y F. Reset Time**. **Re-Partition y Nand Erase deben estar SIN marcar.**
4. **Start** y espera el **PASS** verde.

La tablet se reinicia y llega sola al **Taller WINSOC**. Debe decir **CONECTADA AL PC** en verde.

> Si la tablet **ya tenía WINSOC**, abre el Windows que había. Reiníciala, mantén **Vol+** apenas salga el logo de Samsung y elige **Instalar o reparar Windows**.

| Si ves... | Haz esto |
|---|---|
| "Conecta la tablet al PC" | Cambia de puerto o de cable. Debe ser de datos |
| "No se puede instalar en esta tablet" | Lee el motivo. No se tocó nada: puedes volver a Android |
| "Falta..." algún archivo | Pon el firmware oficial completo (paso 2) y repite |

## Paso 5. Instalar Windows

1. En la carpeta `2_instalador`, clic derecho en **`INSTALAR_WINSOC.bat`** > **Ejecutar como administrador**.
2. Escoge la ISO de Windows ARM64.
3. Revisa que muestre **"WINSOC eMMC-userdata"** y escribe **SI**.
4. Espera a que diga **LISTO**. Puede tardar entre 10 y 40 minutos. **No desconectes el cable.**

Si Windows te ofrece **formatear un disco**, dile que **no** y cierra esa ventana.

Si algo falla a la mitad, vuelve a correr el mismo archivo. Empieza de cero sin problema. Funciona desde Windows 10, pero si se queja en el paso de los drivers, usa un PC con Windows 11.

## Paso 6. Primer arranque

1. Desconecta el cable. La tablet se apaga sola. Préndela con Power.
2. Espera. **Esta parte va lenta** porque la GPU todavía está apagada. "Un momento..." puede durar 20 minutos. Todo el paso 6 tomó unos 25 minutos en nuestra prueba.
3. Escoge idioma, teclado y tu nombre. Si pide red, toca **"No tengo internet"**.
4. Ya en el escritorio, **no toques nada** por un par de minutos. Sale un aviso y se reinicia sola.
5. Al volver ya va fluida, con WiFi, Bluetooth y sonido.

## Paso 7. Revisar

1. Abre **"WINSOC - chequeo"** en el escritorio y espera un minuto. Todo debe salir en verde.

   ![Chequeo con todo en verde](https://raw.githubusercontent.com/Lorito777/winsoc/main/imagenes/chequeo_en_verde.jpg)

2. Abre **"WiFi - mis redes"** y conéctate. Solo aparecen redes de **2,4 GHz**. Tienen que ser WPA2. El menú de WiFi de Windows queda vacío: es normal, usa este.
3. Al prender, la tablet no sabe la hora. Se corrige sola más o menos **un minuto después de conectarse al WiFi**.
4. Si la hora queda corrida, cambia la zona en Configuración > Hora e idioma.

### Recomendado: YouTube fluido

YouTube a veces manda los videos en **AV1**, que este chip no sabe decodificar. Instala en Edge la extensión **[enhanced-h264ify](https://chromewebstore.google.com/detail/enhanced-h264ify/omkfmpieigblcllmkgbflkikinpkodlk)** y deja marcado **solo "Block AV1"**. Desmarca lo demás.

---

## El menú de arranque

Prende la tablet y, **cuando salga el logo de Samsung**, mantén **Vol+**. Se mueve con los botones de volumen y se elige con Power. Desde ahí puedes prender Windows, abrir el taller, ver la batería, reiniciar o apagar.

El mismo botón hace dos cosas, según cuándo lo oprimas:

| Vol+ | Qué abre |
|---|---|
| **Antes** de prender, junto con Power y conectada al PC | El taller |
| **Después** de que salga el logo de Samsung | El menú |

Si no tocas nada, entra directo a Windows. No cambies nada en Device Manager, Boot Manager ni Boot Maintenance Manager si no sabes qué es.

## USB

- La tablet le da corriente a lo que conectas, y sale de su propia batería. Un mouse casi no gasta. Un disco o una capturadora, bastante.
- **Con la batería floja, WINSOC corta el USB** para que la tablet no se apague de golpe. El **Portero de energía** te avisa antes con una notificación. Si te sale, guarda lo que tengas en discos USB.
- Para que el USB vuelva, conecta el cargador, o desconecta el aparato y conéctalo otra vez.
- Expulsa los discos antes de desconectarlos.
- Si un aparato pide demasiada corriente, usa un hub **con su propio cargador**.
- No se puede cargar y usar el USB al mismo tiempo.

**Capturadora HDMI con OBS:** pon en **1280x720** las dos cosas, el lienzo de OBS (Ajustes > Video) y la resolución de la capturadora (en sus propiedades). A 1080p la tablet no alcanza: el sonido sale robótico y el video se atrasa, y OBS no avisa. Al grabar, haz clic derecho sobre la imagen y desmarca **Habilitar vista previa**: OBS sigue grabando y la tablet descansa. Con la vista previa puesta, la imagen puede salir a saltos. Con poca batería, no uses la capturadora con los parlantes a todo volumen.

## Uso diario

- **Cargar apagada:** conéctala y verás el porcentaje. Power corto lo muestra otra vez; Power por 2 segundos prende Windows.
- **Carga rápida:** funciona sola con un cargador USB PD. Si la batería llega a 45 °C baja a carga normal, y vuelve a la rápida cuando se enfría.
- **Batería caliente:** a los 50 °C deja de cargar y vuelve sola por debajo de 47. No es un daño.
- **microSD:** métela y sácala **con la tablet apagada**. Con Windows prendido puede no aparecer. Por ahora es de solo lectura: puedes abrir y copiar lo que tiene, pero no guardar en ella.
- **Actualizaciones de Windows:** te preguntan antes de descargar. Después de una actualización grande, el primer arranque puede ir lento; reinicia una vez.
- **No uses "Inicio avanzado" ni "Restablecer este PC"** en Configuración > Recuperación. Ese modo de Windows no tiene táctil ni USB, y la tablet se queda ahí. Para reparar o empezar de cero usa el taller. Las **versiones nuevas grandes** de Windows no las hemos probado.
- **La clave del WiFi** queda cifrada en la tablet. Copiar el archivo a otro equipo no sirve, pero un programa que ya corra dentro sí podría leerla.

## Problemas comunes

| Qué pasa | Qué hacer |
|---|---|
| "Un momento..." y se reinicia una y otra vez | Entra al taller y corre `ARREGLAR_PRIMER_ARRANQUE.bat` |
| Sale siempre una pantalla azul de recuperación y no sirve el táctil | Entra al taller y corre `SALIR_DE_RECUPERACION.bat`. No borra nada |
| No hay WiFi, Bluetooth o sonido | Entra al taller y corre `COMPLETAR_INSTALACION.bat` |
| El táctil no responde | Lo mismo: `COMPLETAR_INSTALACION.bat` |
| El brillo sube y baja solo | Apaga y prende **Ahorro de energía** en el panel rápido, junto al reloj |
| La pantalla no gira | Apaga la tablet y préndela **sin el cargador** |
| El USB se apagó solo | La batería está floja. Conecta el cargador |
| Las páginas dicen que no son seguras | Mira la hora. Conéctate al WiFi y espera un minuto |
| La microSD no aparece | Apaga la tablet, métela y vuelve a prender |
| No carga | Mira la temperatura en el chequeo. Si está normal, prueba otro cable |
| No prende | Mantén Power y Vol- por 20 segundos. Si sigue igual, déjala cargando un rato |

**Entrar al taller a mano:** desde el menú de arranque, elige **Instalar o reparar Windows**. O con la tablet apagada y conectada al PC, mantén **Vol+ y Power** hasta que aparezca.

Si pides ayuda, manda una foto del chequeo. **No publiques** `wifid_log.txt`: ahí salen los nombres de las redes de tus vecinos.

## Si ya tienes WINSOC

La 1.2 **no actualiza** la 1.0 ni la 1.1: se instala desde cero y **borra Windows, tus programas y tus archivos**.

1. Copia lo que quieras guardar a tu PC o a la nube, y **abre la copia** para comprobar que sirve.
2. Ya tienes el bootloader desbloqueado y el firmware correcto, así que empieza en el [paso 3](#paso-3-armar-el-archivo-de-winsoc).
3. Haz los pasos 3 a 7 completos. **También hay que pasar el archivo nuevo por Odin**, porque cambió el arranque.

## Volver a Android

1. Entra a modo descarga.
2. En Odin pon el firmware oficial completo: **BL**, **AP** y **CSC** (el que dice `CSC`, no `HOME_CSC`).
3. **Start**. Borra Windows y deja la tablet como de fábrica.
4. Cuando Android arranque bien, y solo entonces, puedes bloquear el bootloader si quieres. Knox no vuelve.
