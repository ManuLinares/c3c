// #target: linux-x64
module test;

fn void address_16()
{
	asm { movl $eax, [$bx]; } // #error: '$bx' has the wrong size to be used in an address.
}

fn void address_8()
{
	asm { movl $eax, [$rax + $cl]; } // #error: '$cl' has the wrong size to be used in an address.
}

fn void address_mixed()
{
	asm { movl $eax, [$rax + $ecx]; } // #error: The index register size (32) does not match the base register size (64).
}

fn void address_xmm()
{
	asm { movl $eax, [$xmm0]; } // #error: '$xmm0' has the wrong size to be used in an address.
}

fn void address_scaled_stack_pointer()
{
	asm { movl $eax, [$rax + $rsp * 4]; } // #error: The stack pointer can't be used as an index.
}

fn void address_both_stack_pointer()
{
	asm { movl $eax, [$rsp + $rsp]; } // #error: The stack pointer can't be used as an index.
}

fn void address_scale()
{
	asm { movl $eax, [$rax + $rcx << 4]; } // #error: The index may only be shifted by 0-3.
}

fn void address_negative_index()
{
	asm { movl $eax, [$rax - $rcx]; } // #error: The index can't be subtracted on this target.
}

fn void address_offset()
{
	asm { movl $eax, [$rax + 0x80000000]; } // #error: The offset is limited to 32 bits signed.
}

fn void two_memory_operands()
{
	int a;
	int b;
	asm { movl [&a], [&b]; } // #error: 'movl' can only have a single memory operand.
}

fn void immediate()
{
	long x;
	asm { movb $al, 256; } // #error: 'movb' expected 'ichar' limited to 8 bits.
	asm { addq x, 0x80000000; } // #error: 'addq' expected 'int' limited to 32 bits.
}
