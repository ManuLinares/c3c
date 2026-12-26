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

fn void addresses() @test
{
	int[8] buffer = { 1, 2, 3, 4, 5, 6, 7, 8 };
	int* p = &buffer[2];
	long index = 3;
	int a;
	int b;
	int c;
	int d;
	asm
	{
		movl a, [&buffer + 0];
		movl b, [&buffer + index * 4 + 4];
		movl c, [p - 4];
		movl d, [p + index << 2];
	}
	assert(a == 1 && b == 5 && c == 2 && d == 6);
	asm
	{
		movq $rcx, 2;
		movq $rax, &buffer;
		addl [$rax + $rcx * 4], 100;
	}
	assert(buffer[2] == 103);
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

fn void many_addresses() @test
{
	int[20] buffer;
	asm
	{
		movl [&buffer + 0], 1;
		movl [&buffer + 4], 2;
		movl [&buffer + 8], 3;
		movl [&buffer + 12], 4;
		movl [&buffer + 16], 5;
		movl [&buffer + 20], 6;
		movl [&buffer + 24], 7;
		movl [&buffer + 28], 8;
		movl [&buffer + 32], 9;
		movl [&buffer + 36], 10;
		movl [&buffer + 40], 11;
		movl [&buffer + 44], 12;
		movl [&buffer + 48], 13;
		movl [&buffer + 52], 14;
		movl [&buffer + 56], 15;
		movl [&buffer + 60], 16;
		movl [&buffer + 64], 17;
		movl [&buffer + 68], 18;
		movl [&buffer + 72], 19;
		movl [&buffer + 76], 20;
	}
	int sum;
	foreach (x : buffer) sum += x;
	assert(sum == 210);
}

fn void partial_addresses() @test
{
	int[4] arr = { 1, 2, 3, 4 };
	asm
	{
		movl [&arr], 10;
		movl [&arr + 4], 11;
		movq $rax, &arr;
		movl [$rax + 8], 12;
	}
	assert(arr == (int[4]) { 10, 11, 12, 4 });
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

fn int increase_parameter(int x) @noinline
{
	asm { addl [&x + 0], 1; }
	return x;
}

fn int write_parameter(int x) @noinline
{
	int* p;
	asm { movq p, &x; }
	*p = 9;
	return x;
}

fn void parameter_address() @test
{
	assert(increase_parameter(5) == 6);
	assert(write_parameter(5) == 9);
}

fn void pure_offset() @test
{
	int[2] x;
	asm @pure
	{
		movl [&x], 3;
		movl [&x + 4], 5;
	}
	assert(x == (int[2]) { 3, 5 });
}
