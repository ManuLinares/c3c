module test::inline_asm::aarch64 @feat(AARCH64);

fn void negative_immediate() @test
{
	long m;
	asm { mov m, -3; }
	assert(m == -3);
}

fn void clobbered_registers() @test
{
	long a = 1;
	long b = 2;
	long c;
	asm
	{
		mov $x0, 100;
		mov $x8, 100;
		mov $x9, 100;
		add c, a, b;
	}
	assert(a == 1 && b == 2 && c == 3);
}
