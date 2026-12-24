# La historia de WINSOC

Quiero una tablet con Windows, no me alcanza.

## 1. Entender el arranque (27 y 28 de noviembre de 2026)

Samsung publica el código del kernel de la SM-X200, y por ahí empezó todo. Primero compilamos ese kernel y arrancamos un Linux propio, para poder mirar el hardware por dentro.

**Primer golpe:** un `vbmeta` modificado o vacío deja la tablet en bucle de arranque. La solución fue no tocarlo nunca: se conserva la estructura exacta del `boot.img` original y se cambia solo lo que va adentro.

El 28 de noviembre el bootloader ejecutó código nuestro sin Linux de por medio. Era una pantalla de color, pero demostraba que Samsung cargaba lo que fuera con forma de kernel.

## 2. Una UEFI para una tablet (28 y 29 de noviembre)

Windows en ARM necesita una UEFI que describa el equipo. Partimos de edk2 y escribimos lo que faltaba: botones, reinicio, memoria interna, tablas ACPI y encendido de los núcleos. Esa misma tarde empezaron los primeros intentos de cargar Windows.

El táctil fue más terco. El chip Himax **no guarda su firmware**: hay que cargárselo en cada encendido. Hoy lo hace la UEFI antes de arrancar Windows.

## 3. Los drivers (29 de noviembre a 4 de diciembre)

Windows no trae nada para este chip. Se escribieron desde cero o a partir de ejemplos los drivers de memoria interna, microSD, botones, táctil, pantalla, batería, WiFi, Bluetooth y sonido.

**La memoria interna** es la pieza más delicada, porque ahí viven también el IMEI y el bootloader. El driver le muestra a Windows un disco que es **solo** la partición de datos y revisa los límites dos veces antes de escribir.

**El sonido** pasa por un procesador aparte que hay que encender con una secuencia larga. El archivo con esa receta se llama, sin más explicación, `chicken_curry.txt`.

## 4. La GPU (8 a 10 de diciembre)

gahingwoo estaba haciendo un driver de Windows para la Mali-G52 en placas Rockchip. La GPU es de la misma familia, pero todo lo que la rodea es distinto: relojes, energía y salida de pantalla. Lo portamos a la T618.

Hubo una trampa que costó encontrar: si la pantalla no lee directo de la memoria de la GPU, la CPU copia cada cuadro y todo va a trompicones. Era un ajuste, `ScanOut`, que venía apagado.

## 5. El día que se murió (12 y 13 de diciembre)

Para que la tablet no se calentara, el driver de GPU frenaba el procesador según la temperatura. Un día recibió **una lectura inválida**, le hizo caso y dejó en mal estado el regulador de voltaje de los núcleos grandes. Además la batería se descargó por completo. La tablet no prendía.

Revivió después de una noche cargando y de una UEFI que devolvía ese regulador a su sitio. De ahí salió la regla más importante del proyecto:

> **Nada que toque reguladores, voltajes ni frecuencias del procesador.**

Por eso la CPU va más lenta de lo que podría. Preferimos una tablet lenta a una muerta.

## 6. El decodificador de video (12 a 15 de diciembre)

Con la tablet muerta, aprovechamos para estudiar el **VSP**, el bloque que decodifica video. No tiene documentación pública. Se entendió observando qué escribe el software original en un emulador, y se programó desde las normas públicas de H.264 y VP9.

- **13 de diciembre:** primer video H.264, idéntico bit a bit a FFmpeg.
- **14 de diciembre:** Edge decodifica con el VSP. El mismo video baja del 163 % al 43 % de un núcleo.
- **15 de diciembre:** VP9, comprobado contra libvpx cuadro por cuadro.

También congeló la tablet varias veces. Medimos que el decodificador no puede escribir fuera de la memoria que se le asigna, así que el culpable era una configuración incompleta, no memoria dañada.

## 7. Que lo pueda instalar cualquiera (19 a 22 de diciembre)

Una cosa es que funcione en una tablet y otra que lo instale un desconocido sin romper la suya. Se tiró el método viejo, con microSD y comandos, y se hizo el actual:

- Un **taller** que arranca solo, revisa la tablet y **se niega** si el modelo no es el correcto.
- Los archivos de Samsung salen **de cada tablet**, no de nosotros.
- Un instalador para el PC que solo toca la partición de datos.

La primera instalación limpia falló de formas que nunca habíamos visto:

| Qué pasó | Por qué |
|---|---|
| El asistente de bienvenida se reiniciaba cada 4 minutos | No convive con nuestro driver de GPU. Ahora la GPU se prende después de crear el usuario |
| No había WiFi, Bluetooth ni sonido | Los drivers estaban copiados, pero nadie había creado sus dispositivos |
| Bluetooth solo aparecía con WiFi conectado | El programa solo lo atendía en ese momento |
| Pantalla a trompicones | Otra vez `ScanOut`, que en el Windows viejo se había puesto a mano |

La lección: **lo que arreglas a mano en tu equipo no existe para los demás.**

## 8. La batería (21 y 22 de diciembre)

El driver cargaba con los valores de Samsung, pero sin mirar la temperatura. Android sí la mira. Era fácil taparlo con una advertencia, pero una advertencia no apaga una batería inflada.

Se agregó la lectura del sensor con los límites de la propia tablet, y se comprobó que corta: fingiendo 55 °C, el consumo del cable bajó de 6 a 3 vatios y la batería dejó de recibir carga.

Después el porcentaje empezó a saltar de 30 a 41 en un minuto. Salía solo del voltaje, que sube apenas se enchufa el cable. La solución fue leer cómo lo hace Samsung: el chip **cuenta** la corriente que entra y sale. Ahora hacemos lo mismo.

## Lo que sigue pendiente

- USB (OTG), micrófono, audífonos, cámaras y suspensión.
- Redes WPA3.
- Meter y sacar la microSD con Windows prendido.
- Video HEVC y H.264 con varias franjas por cuadro.
- La versión de 3 GB y la SM-X205.
