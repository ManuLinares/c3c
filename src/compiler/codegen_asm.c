// Copyright (c) 2022 Christoffer Lerno. All rights reserved.
// Use of this source code is governed by a LGPLv3.0
// a copy of which can be found in the LICENSE file.
#include "codegen_internal.h"

static void codegen_asm_int(ExprAsmArg *arg)
{
	if (arg->is_neg)
	{
		scratch_buffer_append_signed_int((int64_t)arg->value);
	}
	else
	{
		scratch_buffer_append_unsigned_int(arg->value);
	}
}

// Create an argument that is a reference to an operand
static void codegen_asm_operand(AsmInlineBlock *block, Expr *expr)
{
	ExprAsmArg *arg = &expr->expr_asm_arg;
	int number = arg->index;
	// The outputs come first, then the inputs.
	if (arg->kind == ASM_ARG_VALUE || (arg->ident.is_input && !arg->ident.copy_output)) number += vec_size(block->output_vars);
	// The default on AArch64 is to use the 64 bit register
	if (asm_target_is_aarch64() && (arg->kind == ASM_ARG_REGVAR || arg->kind == ASM_ARG_VALUE) && type_bit_size(expr->type) == 32)
	{
		scratch_buffer_printf("${%d:w}", number);
		return;
	}
	scratch_buffer_printf("$%d", number);
}

// A register, or something passed in one
static void codegen_asm_reg(AsmInlineBlock *block, Expr *expr)
{
	ExprAsmArg *arg = &expr->expr_asm_arg;
	if (arg->kind != ASM_ARG_REG)
	{
		codegen_asm_operand(block, expr);
		return;
	}
	if (asm_target_is_x86()) scratch_buffer_append_char('%');
	scratch_buffer_append(&arg->reg.ref->name[1]);
}

static void codegen_asm_address(AsmInlineBlock *block, ExprAsmArg *address)
{
	Expr *base = exprptr(address->base);
	Expr *index = exprptrzero(address->idx);
	const char *sign = address->neg_offset ? "-" : "";
	unsigned long long offset = (unsigned long long)address->offset;
	int shift = index ? (int)(address->offset_type - ASM_SCALE_1) : 0;
	if (asm_target_is_aarch64())
	{
		scratch_buffer_append_char('[');
		codegen_asm_reg(block, base);
		if (offset) scratch_buffer_printf(",%s%llu", sign, offset);
		if (index)
		{
			scratch_buffer_append_char(',');
			codegen_asm_reg(block, index);
		}
		if (shift) scratch_buffer_printf(",lsl #%d", shift);
		scratch_buffer_append_char(']');
		return;
	}
	if (offset || asm_target_is_riscv()) scratch_buffer_printf("%s%llu", sign, offset);
	scratch_buffer_append_char('(');
	codegen_asm_reg(block, base);
	if (index)
	{
		scratch_buffer_append_char(',');
		codegen_asm_reg(block, index);
		scratch_buffer_printf(",%d", 1 << shift);
	}
	scratch_buffer_append_char(')');
}

static void codegen_asm_arg(AsmInlineBlock *block, Expr *expr)
{
	ExprAsmArg *arg = &expr->expr_asm_arg;
	switch (arg->kind)
	{
		case ASM_ARG_INT:
			if (asm_target_is_x86()) scratch_buffer_append("$$");
			codegen_asm_int(arg);
			return;
		case ASM_ARG_REG:
		case ASM_ARG_VALUE:
		case ASM_ARG_REGVAR:
		case ASM_ARG_MEMVAR:
		case ASM_ARG_MEMADDR:
			codegen_asm_reg(block, expr);
			return;
		case ASM_ARG_ADDR:
			codegen_asm_address(block, arg);
			return;
	}
	UNREACHABLE_VOID
}

const char *codegen_create_asm(Ast *ast)
{
	ASSERT(ast->ast_kind == AST_ASM_BLOCK_STMT);
	scratch_buffer_clear();
	AsmInlineBlock *block = ast->asm_block_stmt.block;
	for (AstId next = block->asm_stmt; next; next = astptr(next)->next)
	{
		Ast *stmt = astptr(next);
		if (stmt->ast_kind == AST_ASM_LABEL)
		{
			scratch_buffer_printf("${:private}%s.${:uid}:\n", stmt->asm_label);
			continue;
		}
		scratch_buffer_append(stmt->asm_stmt.instruction);
		scratch_buffer_append_char(' ');
		bool is_x86 = asm_target_is_x86();
		int arg_count = vec_size(stmt->asm_stmt.args);
		for (int i = 0; i < arg_count; i++)
		{
			if (i > 0) scratch_buffer_append(", ");
			// AT&T syntax has the arguments in reverse order.
			codegen_asm_arg(block, stmt->asm_stmt.args[is_x86 ? arg_count - 1 - i : i]);
		}
		scratch_buffer_append_char('\n');
	}
	return scratch_buffer_copy();
}