module test::inline_asm::x64 @feat(X86_64);

fn void instruction_slots() @test
{
	int d = 10;
	asm { decl d; }
	assert(d == 9);
	int value = 5;
	asm
	{
		movl $eax, 5;
		movl $ecx, 8;
		cmpxchgl value, $ecx;
	}
	assert(value == 8);
}

fn void negative_immediate() @test
{
	long m = 5;
	asm { addq m, -7; }
	assert(m == -2);
	asm { movq m, -3; }
	assert(m == -3);
}

fn long overwrite_arguments(long a, long b) @noinline
{
	long c;
	asm
	{
		movq $rdi, 100;
		movq $rsi, 200;
		movq c, $rdi;
		addq c, $rsi;
	}
	return a + b * 10 + c * 100;
}

fn void clobbered_registers() @test
{
	assert(overwrite_arguments(1, 2) == 30021);
}

module test::inline_asm::x64_memory @feat(X86_64);

fn long add_five(long a, long b) @noinline => a + b + 5;

fn long load_before_store(long* p, bool use_value) @noinline
{
	long value = *p;
	asm @pure { movq [p], 9; }
	if (use_value) return add_five(1, value) * 2;
	return 0;
}

fn void store_through_pointer() @test
{
	long x = 1;
	assert(load_before_store(&x, true) == 14 && x == 9);
}

fn void sign_extended_immediates() @test
{
	long x = 5;
	long y = 5;
	asm
	{
		xorq x, 0xFFFFFFFFFFFFFFFF;
		orq y, 0xFFFFFFFFFFFFFFF0;
	}
	assert(x == -6 && y == -11);
}
