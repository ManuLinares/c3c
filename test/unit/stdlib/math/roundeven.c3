module roundeven_test;
import std::math;

fn void roundeven_double() @test
{
	double[*] input    = { 0.5, 1.5, 2.5, 3.5, -0.5, -1.5, -2.5, 3.7, -3.2, 4503599627370497.0, 0.0 };
	double[*] expected = { 0.0, 2.0, 2.0, 4.0, -0.0, -2.0, -2.0, 4.0, -3.0, 4503599627370497.0, 0.0 };
	foreach (i, x : input)
	{
		double r = math::roundeven(x);
		assert(r == expected[i], "roundeven(%s) = %s, expected %s", x, r, expected[i]);
		assert(math::signbit(r) == math::signbit(expected[i]), "roundeven(%s) sign", x);
	}
}

fn void roundeven_float() @test
{
	float[*] input    = { 0.5f, 1.5f, 2.5f, -2.5f, 2.6f };
	float[*] expected = { 0.0f, 2.0f, 2.0f, -2.0f, 3.0f };
	foreach (i, x : input)
	{
		assert(math::roundeven(x) == expected[i], "roundeven(%s)", x);
	}
}
