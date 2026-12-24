/** @file
  WINSOC - DSDT minima: los 8 nucleos del Unisoc T618.
  (Los dispositivos: pantalla, almacenamiento, botones... iran llegando.)
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/

DefinitionBlock ("Dsdt.aml", "DSDT", 2, "WINSOC", "WINSOCT8", 0x00000001)
{
  Scope (\_SB)
  {
    Device (CPU0) { Name (_HID, "ACPI0007") Name (_UID, 0) Method (_STA) { Return (0xF) } }
    Device (CPU1) { Name (_HID, "ACPI0007") Name (_UID, 1) Method (_STA) { Return (0xF) } }
    Device (CPU2) { Name (_HID, "ACPI0007") Name (_UID, 2) Method (_STA) { Return (0xF) } }
    Device (CPU3) { Name (_HID, "ACPI0007") Name (_UID, 3) Method (_STA) { Return (0xF) } }
    Device (CPU4) { Name (_HID, "ACPI0007") Name (_UID, 4) Method (_STA) { Return (0xF) } }
    Device (CPU5) { Name (_HID, "ACPI0007") Name (_UID, 5) Method (_STA) { Return (0xF) } }
    Device (CPU6) { Name (_HID, "ACPI0007") Name (_UID, 6) Method (_STA) { Return (0xF) } }
    Device (CPU7) { Name (_HID, "ACPI0007") Name (_UID, 7) Method (_STA) { Return (0xF) } }

    // Botones (volumen +/- y power) -> teclado virtual de Windows (driver WinsocKeys)
    Device (KEYS)
    {
      Name (_HID, "WSOC0001")
      Name (_UID, 0)
      Name (_CRS, ResourceTemplate ()
      {
        Memory32Fixed (ReadWrite, 0x32100000, 0x00030000)   // bus ADI -> PMIC (vol-, power)
        Memory32Fixed (ReadWrite, 0x32070000, 0x00001000)   // GPIO (vol+)
      })
      Method (_STA) { Return (0xF) }
    }

    // Lector MicroSD (Unisoc sdhc-r11p1, "sdio0").  El UEFI ya le dio corriente
    // (PMIC) y reloj.  Driver: WinsocSd (miniport de sdport.sys).  No usamos
    // PNP0D40 porque el driver estandar no soporta las rarezas de Unisoc
    // (reloj base 0 en CAP, deteccion de tarjeta por GPIO).
    Device (SDC0)
    {
      Name (_HID, "WSOC0004")
      Name (_UID, 0)
      Name (_CCA, 0)              // el DMA no es coherente con las caches
      Name (_CRS, ResourceTemplate ()
      {
        Memory32Fixed (ReadWrite, 0x71100000, 0x00001000)
        Interrupt (ResourceConsumer, Level, ActiveHigh, Exclusive) { 51 }   // GIC SPI 19
      })
      Method (_STA) { Return (0xF) }

      Device (SDMM)               // la ranura: tarjeta removible
      {
        Name (_ADR, 0)
        Method (_RMV) { Return (1) }
      }
    }

    // Pantalla: el panel integrado de la tablet (1200x1920 en 0x9E000000, el
    // mismo marco que dibuja el UEFI) -> driver WinsocPantalla (solo imagen).
    // Existe para que Windows sepa que la pantalla es INTEGRADA y la una con
    // la pantalla tactil.  Sin recursos: el driver usa el marco del arranque.
    // v09r: bateria (medidor FGU del PMIC SC2730). Sin _CRS: el driver mapea el bus
    // ADI por su cuenta (ya lo declara KEYS y no se puede declarar dos veces).
    Device (BAT0)
    {
      Name (_HID, "WSOC0007")
      Name (_UID, 0)
      Method (_STA) { Return (0xF) }
    }

    // v10e: GPU Mali-G52 MP2 (sharkl5Pro.dtsi: gpu@60000000, GIC SPI 60 = JOB/MMU/GPU).
    // Primer recurso = registros de la GPU (asi lo busca maliwddm); segundo = GPU_APB (relojes y reset).
    Device (GPU0)
    {
      Name (_HID, "WSOC7402")
      Name (_UID, 0)
      Name (_CCA, 0)              // v10f: la Mali NO es coherente con las caches del CPU (como en edk2-rk3576)
      Method (_STA) { Return (0xF) }
      Name (_CRS, ResourceTemplate () {
        Memory32Fixed (ReadWrite, 0x60000000, 0x00100000)
        Memory32Fixed (ReadWrite, 0x60100000, 0x00020000)
        // v10g: la memoria del panel (GOP modo 1, 1200x1920). Asi Windows ve que la GPU es la
        // duena de la pantalla del arranque y Basic Display se la entrega (AcquirePostDisplayOwnership)
        Memory32Fixed (ReadWrite, 0x9E000000, 0x008CA000)
        Interrupt (ResourceConsumer, Level, ActiveHigh, Shared) { 92 }   // GIC SPI 60
      })
    }

    // v10g: DISP (WSOC0006, WinsocPantalla) quitado: la pantalla es de GPU0

    // Memoria interna eMMC (Unisoc sdhc-r11p1 en 0x71400000) -> driver
    // WinsocEmmc (miniport de Storport).  El driver NO muestra la eMMC entera:
    // solo la particion "userdata" (la de WINSOC), y en esta version solo lee.
    // Sin interrupcion: el driver espera por sondeo, igual que el UEFI.
    Device (EMMC)
    {
      Name (_HID, "WSOC0005")
      Name (_UID, 0)
      Name (_CCA, 0)
      Name (_CRS, ResourceTemplate ()
      {
        Memory32Fixed (ReadWrite, 0x71400000, 0x00001000)
      })
      Method (_STA) { Return (0xF) }
    }

    // Pantalla tactil Himax HX83102E (SPI2) -> driver WinsocTouch
    Device (TCHS)
    {
      Name (_HID, "WSOC0002")
      Name (_UID, 0)
      Name (_CRS, ResourceTemplate ()
      {
        Memory32Fixed (ReadWrite, 0x70A00000, 0x00001000)   // SPI2
      })
      Method (_STA) { Return (0xF) }
    }

  }
}
