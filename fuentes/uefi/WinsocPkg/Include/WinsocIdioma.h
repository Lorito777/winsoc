/** @file
  Proyecto WINSOC - idioma de los textos en pantalla. Espanol, o ingles compilando con -D WINSOC_EN=TRUE.
  SPDX-License-Identifier: BSD-2-Clause-Patent
**/
#ifndef WINSOC_IDIOMA_H_
#define WINSOC_IDIOMA_H_
#ifdef WINSOC_EN_BUILD
#define IDI(Es, En)  En
#else
#define IDI(Es, En)  Es
#endif
#endif
