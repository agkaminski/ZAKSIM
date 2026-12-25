; ZAKSIM - test program for ZAK181: colours, CF card, interrupts and sound
;
; Shows all colours, the character set and the name of the CF card, copies the sector 0
; of the card to the sector 1 and then counts frames.
;
; Build: sdasz80 -o demo.s && sdldz80 -i demo.ihx demo.rel && sdobjcopy -I ihex -O binary demo.ihx demo.bin

	.module	demo
	.area	CODE (ABS)
	.hd64

; On-chip registers
TCR	= 0x10
DCNTL	= 0x32
IL	= 0x33
ITC	= 0x34
RCR	= 0x36
CBR	= 0x38
BBR	= 0x39
CBAR	= 0x3a
OMCR	= 0x3e

; Computer
VBLANK	= 0x40
ROMOFF	= 0x60
AYADDR	= 0xc0
AYDATA	= 0xc1
CFDATA	= 0xe0
CFFEAT	= 0xe1
CFCOUNT	= 0xe2
CFLBA0	= 0xe3
CFLBA1	= 0xe4
CFLBA2	= 0xe5
CFDEV	= 0xe6
CFCMD	= 0xe7

; Video memory is mapped at 0xc000, common area 1
CHARS	= 0xc000
COLOURS	= 0xe000

BUFFER	= 0x8000
FRAMES	= 0x8200

	.org	0x0000
	jp	start

	.org	0x0040		; interrupt vectors, I = 0
	.dw	ignore		; INT1
	.dw	vblank		; INT2

start:
	xor	a
	out0	(RCR), a	; no refresh
	out0	(DCNTL), a	; no wait states
	out0	(OMCR), a
	ld	a, #0xf0	; 0xfc000 = 0xc000 + 0xf0000
	out0	(CBR), a
	ld	a, #0xc0	; bank area from 0x0000, it isn't moved
	out0	(CBAR), a
	ld	sp, #0xc000

	; Copy the EPROM to the RAM under it, through another address
	ld	hl, #0x0000
	ld	de, #0x4000
	ld	bc, #0x1000
	ldir
	jp	0x4000 + moved
moved:
	ld	a, #1
	out0	(ROMOFF), a
	ld	hl, #0x4000
	ld	de, #0x0000
	ld	bc, #0x1000
	ldir
	jp	running
running:

	; Scroll 0, font bank 0
	ld	a, #7
	out	(AYADDR), a
	ld	a, #0x7e	; port A is an output, tone in the channel A
	out	(AYDATA), a
	ld	a, #14
	out	(AYADDR), a
	xor	a
	out	(AYDATA), a

	; Clear the screen, white on black
	ld	hl, #CHARS
	ld	de, #CHARS + 1
	ld	bc, #0x1fff
	ld	(hl), #0x20
	ldir
	ld	hl, #COLOURS
	ld	de, #COLOURS + 1
	ld	bc, #0x1fff
	ld	(hl), #0x07
	ldir

	ld	hl, #title
	ld	de, #CHARS + 2 * 128 + 2
	call	print

	; 16 x 16 fields with all pairs of colours
	xor	a
	ld	hl, #COLOURS + 5 * 128 + 2
rows:
	push	hl
	ld	b, #16
fields:
	ld	(hl), a
	inc	hl
	ld	(hl), a
	inc	hl
	ld	(hl), a
	inc	hl
	add	a, #0x10	; the next background
	djnz	fields
	pop	hl
	push	hl
	res	5, h		; the same place with characters
	ld	b, #16
letters:
	inc	hl
	ld	(hl), #0x41	; A
	inc	hl
	inc	hl
	djnz	letters
	pop	hl
	ld	de, #128
	add	hl, de
	inc	a		; the next foreground
	cp	#0x10
	jr	nz, rows

	; Character set
	ld	hl, #CHARS + 23 * 128 + 2
	xor	a
set:
	ld	(hl), a
	inc	hl
	inc	a
	jr	z, card
	ld	b, a
	and	#0x3f
	ld	a, b
	jr	nz, set
	ld	de, #64
	add	hl, de
	jr	set

card:
	call	ready
	ld	a, #0x01	; 8-bit data
	out	(CFFEAT), a
	ld	a, #0xef
	out	(CFCMD), a
	call	ready
	jr	c, failed
	ld	a, #0xec	; IDENTIFY
	out	(CFCMD), a
	call	read
	jr	c, failed

	; The name has bytes swapped
	ld	hl, #BUFFER + 2 * 27
	ld	de, #CHARS + 30 * 128 + 12
	ld	b, #20
name:
	ld	c, (hl)
	inc	hl
	ld	a, (hl)
	inc	hl
	ld	(de), a
	inc	de
	ld	a, c
	ld	(de), a
	inc	de
	djnz	name

	ld	a, #0
	call	address
	ld	a, #0x20	; READ SECTORS
	out	(CFCMD), a
	call	read
	jr	c, failed
	ld	a, #1
	call	address
	ld	a, #0x30	; WRITE SECTORS
	out	(CFCMD), a
	call	ready
	jr	c, failed
	ld	hl, #BUFFER
	ld	bc, #CFDATA	; B = 0, 256 bytes
	otir
	otir
	call	ready
	jr	c, failed
	ld	hl, #passed
	jr	result
failed:
	ld	hl, #error
result:
	ld	de, #CHARS + 30 * 128 + 2
	call	print

	; A tone, 440 Hz
	xor	a
	out	(AYADDR), a
	ld	a, #223
	out	(AYDATA), a
	ld	a, #1
	out	(AYADDR), a
	xor	a
	out	(AYDATA), a
	ld	a, #8
	out	(AYADDR), a
	ld	a, #10
	out	(AYDATA), a

	; Count frames
	xor	a
	ld	(FRAMES), a
	ld	i, a
	ld	a, #0x40
	out0	(IL), a
	ld	a, #0x04
	out0	(ITC), a
	ei
wait:
	halt
	ld	a, (FRAMES)
	ld	de, #CHARS + 32 * 128 + 2
	call	hex
	jr	wait

vblank:
	push	af
	out0	(VBLANK), a
	ld	a, (FRAMES)
	inc	a
	ld	(FRAMES), a
	cp	#30
	jr	nz, vblank1
	ld	a, #8		; be quiet
	out	(AYADDR), a
	xor	a
	out	(AYDATA), a
vblank1:
	pop	af
ignore:
	ei
	ret

; Wait for the end of the command. Returns C if there was an error.
ready:
	in0	a, (CFCMD)
	rla
	jr	c, ready
	rra
	rra
	ret

; Sector number in A
address:
	out	(CFLBA0), a
	xor	a
	out	(CFLBA1), a
	out	(CFLBA2), a
	inc	a
	out	(CFCOUNT), a
	ld	a, #0xe0
	out	(CFDEV), a
	ret

; Data of the command to the buffer
read:
	call	ready
	ret	c
	ld	hl, #BUFFER
	ld	bc, #CFDATA
	inir
	inir
	ret

print:
	ld	a, (hl)
	or	a
	ret	z
	ld	(de), a
	inc	hl
	inc	de
	jr	print

hex:
	push	af
	rrca
	rrca
	rrca
	rrca
	call	digit
	pop	af
digit:
	and	#0x0f
	add	a, #0x90
	daa
	adc	a, #0x40
	daa
	ld	(de), a
	inc	de
	ret

title:
	.asciz	"ZAK181 test: 16 foreground and 16 background colours"
passed:
	.asciz	"CF OK"
error:
	.asciz	"CF error"
