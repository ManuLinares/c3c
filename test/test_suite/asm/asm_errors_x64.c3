// #target: linux-x64
module test;

fn void immediate()
{
	long x;
	asm { movb $al, 256; } // #error: 'movb' expected 'ichar' limited to 8 bits.
	asm { addq x, 0x80000000; } // #error: 'addq' expected 'int' limited to 32 bits.
}
