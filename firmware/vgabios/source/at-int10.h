/*
 * 80286 INT 10h paths. This file is part of the LGPL VGA BIOS.
 *
 * INT10_CALL has saved ES, DS and PUSHA. Use its stack frame for results
 * and leave all arguments intact when tail-calling the C dispatcher.
 */
#define AT_BP  6[bp]
#define AT_BX 10[bp]
#define AT_DX 12[bp]
#define AT_CX 14[bp]
#define AT_AX 16[bp]
#define AT_ES 20[bp]

ASM_START
at_int10:
  mov   bp, sp
  push  # BIOSMEM_SEG
  pop   ds
  cmp   ah, #0x0e
  je    at_teletype
  mov   bx, AT_BX
  mov   bl, bh
  xor   bh, bh
  shl   bx, 1                    ; BX indexes the cursor words in the BDA
  cmp   ah, #0x02
  je    at_set_cursor
  cmp   ah, #0x03
  je    at_get_cursor
  cmp   ah, #0x13
  je    at_text
  cmp   ah, #0x08
  jb    at_c
  cmp   ah, #0x0a
  jbe   at_text
  cmp   ah, #0x0c
  je    at_pixel
  cmp   ah, #0x0d
  je    at_pixel
at_c:
  push  #0xc000
  pop   ds
  jmp   _int10_func

at_get_cursor:
  xor   cx, cx
  xor   dx, dx
  cmp   bx, #16
  jae   at_get_done
  mov   cx, BIOSMEM_CURSOR_TYPE
  mov   dx, BIOSMEM_CURSOR_POS[bx]
at_get_done:
  mov   AT_CX, cx
  mov   AT_DX, dx
  ret

at_teletype:
  xor   bx, bx
  mov   bl, BIOSMEM_CURRENT_PAGE ; AH=0Eh ignores the supplied BH
  shl   bx, 1
at_text:
  mov   si, #0xb800
  cmp   byte BIOSMEM_CURRENT_MODE, #3
  jbe   at_segment
  cmp   byte BIOSMEM_CURRENT_MODE, #7
  jne   at_c
  mov   si, #0xb000
at_segment:
  mov   es, si
  cld
  cmp   ah, #0x13
  je    at_string
  xor   dx, dx
  cmp   bx, #16
  jae   at_no_cursor
  mov   dx, BIOSMEM_CURSOR_POS[bx]
at_no_cursor:
  cmp   ah, #0x0e
  jne   at_character

  ; Fall back before the store if this character would cause a scroll.
  cmp   al, #0x20
  jb    at_control
  call  at_text_address
  inc   dl
  cmp   dl, BIOSMEM_NB_COLS
  jne   at_print
  xor   dl, dl
  inc   dh
  cmp   dh, BIOSMEM_NB_ROWS
  ja    at_c
at_print:
  seg   es
  mov   [di], al                 ; keep the existing attribute
  or    bx, bx
  jnz   at_set_cursor
  ; Page zero has no padding offset. The next cell follows the byte
  ; just written, even on a line wrap.
  mov   BIOSMEM_CURSOR_POS, dx
  shr   di, 1
  inc   di
  jmp   at_crtc

at_control:
  cmp   al, #0x0d
  jne   at_try_lf
  xor   dl, dl
  jmp   at_set_cursor
at_try_lf:
  cmp   al, #0x0a
  jne   at_try_bs
  cmp   dh, BIOSMEM_NB_ROWS
  jae   at_c
  inc   dh
  jmp   at_set_cursor
at_try_bs:
  cmp   al, #8
  jne   at_c
  or    dl, dl
  jz    at_set_cursor
  dec   dl

  ; BX = page * 2, DX = row:column. Update inactive pages in the BDA only.
at_set_cursor:
  cmp   bx, #16
  jae   at_done
  mov   BIOSMEM_CURSOR_POS[bx], dx
  mov   al, BIOSMEM_CURRENT_PAGE
  shl   al, 1
  cmp   al, bl
  jne   at_done
  call  at_cell
  or    bx, bx
  jz    at_crtc
  ; SCREEN_IO_START rounds the size in cells, not bytes.
  mov   al, BIOSMEM_NB_ROWS
  inc   al
  mul   byte BIOSMEM_NB_COLS
  mov   al, #0xff
  inc   ax
  shr   bx, 1
  mul   bx
  add   di, ax
at_crtc:
  mov   dx, BIOSMEM_CRTC_ADDRESS
  mov   ax, di
  mov   al, #0x0e
  out   dx, ax
  mov   ax, di
  mov   ah, al
  mov   al, #0x0f
  out   dx, ax
at_done:
  ret

  ; AH=08h/09h/0Ah do not advance the cursor.
at_character:
  call  at_text_address
  cmp   ah, #0x08
  jne   at_write
  seg   es
  mov   ax, [di]
  mov   AT_AX, ax
  ret
at_write:
  jcxz  at_done
  cmp   ah, #0x09
  jne   at_chars_only
  mov   ah, AT_BX
  rep
  stosw
  ret
at_chars_only:
  stosb
  inc   di
  loop  at_chars_only
  ret

  ; DI = DH * columns + DL. All standard widths fit in one byte.
at_cell:
  mov   al, dh
  mul   byte BIOSMEM_NB_COLS
  add   al, dl
  adc   ah, #0
  mov   di, ax
  ret

  ; ES:DI = text cell. Match SCREEN_MEM_START even after a font change
  ; when the BDA page size may no longer be rounded up to 256 bytes.
at_text_address:
  push  ax
  call  at_cell
  shl   di, 1
  or    bx, bx
  jz    at_address_done
  push  dx
  mov   al, BIOSMEM_NB_ROWS
  inc   al
  mul   byte BIOSMEM_NB_COLS
  shl   ax, 1
  mov   al, #0xff
  inc   ax
  shr   ax, 1
  mul   bx
  add   di, ax
  pop   dx
at_address_done:
  pop   ax
  ret

  ; AH=13h. Preflight a single row so a control character, wrap or
  ; scroll can still be processed entirely by the general implementation.
at_string:
  cmp   bx, #16
  jae   at_c
  cmp   dh, #0xff
  jne   at_string_pos
  mov   dx, BIOSMEM_CURSOR_POS[bx]
at_string_pos:
  cmp   dh, BIOSMEM_NB_ROWS
  ja    at_c
  xor   ax, ax
  mov   al, dl
  add   ax, cx
  jc    at_c
  cmp   ax, BIOSMEM_NB_COLS
  jae   at_c
  call  at_text_address
  add   dl, cl
  jcxz  at_string_done
  mov   si, AT_BP
  mov   ds, AT_ES
  mov   ax, AT_AX
  and   ax, #2
  shr   ax, 1
  inc   ax                       ; source stride 1 or 2
at_scan:
  cmp   byte [si], #0x20
  jb    at_c
  add   si, ax
  jc    at_c                     ; avoid a word read across offset ffff
  loop  at_scan
  mov   si, AT_BP
  mov   cx, AT_CX
  cmp   al, #2
  je    at_pairs
  mov   ah, AT_BX
at_letters:
  lodsb
  stosw
  loop  at_letters
  jmp   at_string_restore
at_pairs:
  rep
  movsw
at_string_restore:
  push  # BIOSMEM_SEG
  pop   ds
at_string_done:
  test  byte AT_AX, #1
  jnz   at_set_cursor
  ret

  ; AH=0Ch/0Dh. Keep the C handler for the interleaved CGA modes.
at_pixel:
  mov   al, BIOSMEM_CURRENT_MODE
  cmp   al, #0x6a
  je    at_planar
  cmp   al, #0x0d
  jb    at_c
  cmp   al, #0x13
  jb    at_planar
  jne   at_c
  push  #0xa000
  pop   es
  mov   ax, dx
  mul   word BIOSMEM_NB_COLS
  shl   ax, 3
  add   ax, cx
  mov   di, ax
  mov   ax, AT_AX
  cmp   ah, #0x0d
  je    at_linear_read
  stosb
  ret
at_linear_read:
  seg   es
  mov   al, [di]
  mov   AT_AX, al
  ret

at_planar:
  push  #0xa000
  pop   es
  mov   ax, dx
  mul   word BIOSMEM_NB_COLS
  mov   di, cx
  shr   di, 3
  add   di, ax
  and   cl, #7
  mov   ch, #0x80
  shr   ch, cl                   ; bit within the addressed byte
  mov   dx, # VGAREG_GRDC_ADDRESS
  mov   ax, AT_AX
  cmp   ah, #0x0d
  je    at_planar_read
  mov   ah, ch
  mov   al, #8
  out   dx, ax                   ; bit mask
  mov   ax, #0x0205
  out   dx, ax                   ; write mode 2
  seg   es
  mov   al, [di]                 ; load all four latches before the store
  test  byte AT_AX, #0x80
  jz    at_planar_store
  mov   ax, #0x1803
  out   dx, ax                   ; XOR
at_planar_store:
  mov   al, AT_AX
  seg   es
  mov   [di], al
  mov   ax, #0xff08
  out   dx, ax
  mov   ax, #0x0005
  out   dx, ax
  mov   ax, #0x0003
  out   dx, ax
  ret
at_planar_read:
  mov   ax, #4                   ; read map select, starting at plane 0
  mov   bx, #1                   ; BH = result, BL = plane bit
at_read_plane:
  out   dx, ax
  seg   es
  test  [di], ch
  jz    at_next_plane
  or    bh, bl
at_next_plane:
  shl   bl, 1
  inc   ah
  cmp   ah, #4
  jb    at_read_plane
  mov   AT_AX, bh
  ret
ASM_END

#undef AT_BP
#undef AT_BX
#undef AT_DX
#undef AT_CX
#undef AT_AX
#undef AT_ES
