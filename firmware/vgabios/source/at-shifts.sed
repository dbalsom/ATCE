# bcc -0 uses CL as a temporary for constant shifts of AX, and emits
# two single-bit shifts for a count of two. Leave inline assembly alone.
/^!BCC_ASM$/,/^!BCC_ENDASM$/b
/^mov	cl,\*[2-7]$/b pair
/^sh[lr]	ax,\*1$/!b

:pair
$!N
s/^mov	cl,\*\([2-7]\)\n\(sh[lr]\)	ax,cl$/\2	ax,*\1/
t
s/^\(sh[lr]	ax,\)\*1\n\1\*1$/\1*2/
t
# No match. Keep the first instruction and reconsider the second.
P
D
