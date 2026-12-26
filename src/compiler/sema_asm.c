// Copyright (c) 2022-2026 Christoffer Lerno and contributors. All rights reserved.
// Use of this source code is governed by a LGPLv3.0
// a copy of which can be found in the LICENSE file.

#include "sema_internal.h"
#include "compiler/asm/x86.h"
#include "compiler/asm/riscv.h"

static inline bool sema_analyse_asm_instruction(SemaContext *context, AsmInlineBlock *block, Ast *asm_stmt);

// Add a single clobber to a block.
static inline void sema_add_clobber(AsmInlineBlock *block, int index)
{
	clobbers_add(&block->clobbers, index);
}

// Add a full clobber mask to the clobbers.
static inline void sema_add_clobbers(AsmInlineBlock *block, Clobbers *clobbers)
{
	for (int i = 0; i < CLOBBER_FLAG_ELEMENTS; i++)
	{
		block->clobbers.mask[i] |= clobbers->mask[i];
	}
}


static bool asm_reg_is_stack_pointer(AsmRegister *reg)
{
	switch (compiler.platform.arch)
	{
		case ARCH_TYPE_X86:
		case ARCH_TYPE_X86_64:
			return reg->clobber_index == X86_RSP;
		case ARCH_TYPE_RISCV32:
		case ARCH_TYPE_RISCV64:
			return reg->clobber_index == RISCV_X2;
		default:
			// The index is shared with the zero register.
			return str_eq(reg->name, "$sp");
	}
}

static AsmArgBits asm_address_bits(void)
{
	switch (compiler.platform.arch)
	{
		case ARCH_TYPE_X86:
		case ARCH_TYPE_RISCV32: return ARG_BITS_32;
		case ARCH_TYPE_X86_64:  return ARG_BITS_32 | ARG_BITS_64;
		default:                return ARG_BITS_64;
	}
}


static inline Type *max_supported_imm_int(bool is_signed, AsmArgType arg)
{
	// We don't support i128 as imm ints as no targets do.
	int ibits = arg_bits_max(arg.imm_arg_ibits, 64);
	int ubits = arg_bits_max(arg.imm_arg_ubits, 64);
	if (!ibits && !ubits) return NULL;
	if (!ubits || (is_signed && ibits)) return type_int_signed_by_bitsize(next_highest_power_of_2(ibits));
	return type_int_unsigned_by_bitsize(next_highest_power_of_2(ubits));
}

static inline Decl *sema_resolve_external_symbol(SemaContext *context, Expr *expr, const char *name)
{
	Decl *decl = sema_resolve_symbol(context, name, NULL, expr->loc);
	if (!decl) return NULL;

	if (decl->decl_kind != DECL_VAR)
	{
		SEMA_ERROR(expr, "Expected a global or local variable.");
		return NULL;
	}
	if (IS_OPTIONAL(decl))
	{
		SEMA_ERROR(expr, "Optional variables are not allowed in asm.");
		return NULL;
	}
	if (decl->var.kind == VARDECL_PARAM && context->call_env.is_naked_fn && !(context->active_scope.flags & SCOPE_MACRO))
	{
		SEMA_ERROR(expr, "Function parameters in '@naked' functions may not be directly referenced.");
		return NULL;
	}
	return decl;
}
static inline bool sema_reg_int_supported_type(AsmArgType arg, Type *type)
{
	ASSERT(type_flatten(type) == type);
	BitSize bits = type_bit_size(type);
	return next_highest_power_of_2(arg_bits_max(arg.ireg_bits, (int)bits)) == bits;
}


static inline bool sema_reg_float_supported_type(AsmArgType arg, Type *type)
{
	ASSERT(type_flatten(type) == type);
	if (!arg.float_bits) return false;
	return type_bit_size(type) == next_highest_power_of_2(arg_bits_max(arg.float_bits, 0));
}

static inline bool sema_asm_imm_fits(Int i, AsmArgType arg_type)
{
	// There are no targets with more than 64 bit immediates.
	int ibits = arg_bits_max(arg_type.imm_arg_ibits, 64);
	int ubits = arg_bits_max(arg_type.imm_arg_ubits, 64);
	// 64 bit instructions sign extend smaller immediates.
	if (!i.i.high && ibits && (arg_type.ireg_bits & ARG_BITS_64) && i.i.low >= (uint64_t)(INT64_MIN >> (64 - ibits))) return true;
	if (int_is_neg(i)) return ibits && int_fits(i, TYPE_I64) && int_to_i64(i) >= INT64_MIN >> (64 - ibits);
	if (i.i.high) return false;
	if (ubits && i.i.low <= UINT64_MAX >> (64 - ubits)) return true;
	return ibits && i.i.low <= (uint64_t)INT64_MAX >> (64 - ibits);
}

static inline bool sema_check_asm_arg_const_int(SemaContext *context, AsmInstruction *instr, AsmArgType arg_type, Expr *expr, Expr *int_expr)
{
	Int i = int_expr->const_expr.ixx;
	Type *type = max_supported_imm_int(type_kind_is_signed(i.type), arg_type);
	if (!type)
	{
		RETURN_SEMA_ERROR(expr, "'%s' does not support a direct integer constant here.", instr->name);
	}
	if (!sema_asm_imm_fits(i, arg_type))
	{
		RETURN_SEMA_ERROR(expr, "'%s' expected %s limited to %d bits.", instr->name, type_quoted_error_string(type),
				  arg_bits_max(type_is_signed(type) ? arg_type.imm_arg_ibits : arg_type.imm_arg_ubits, 64));
	}
	expr->expr_asm_arg.kind = ASM_ARG_INT;
	expr->expr_asm_arg.is_neg = int_is_neg(i);
	expr->expr_asm_arg.value = i.i.low;
	expr->type = type;
	return true;
}

static inline bool sema_check_asm_arg(SemaContext *context, AsmInlineBlock *block, AsmInstruction *instr, AsmArgType arg_type, Expr *expr);

static inline bool sema_check_asm_address_reg(SemaContext *context, AsmInlineBlock *block, AsmInstruction *instr, Expr *expr, int *bits)
{
	AsmArgType address_type = { .ireg_bits = asm_address_bits() }; // NOLINT
	switch (expr->expr_asm_arg.kind)
	{
		case ASM_ARG_REG:
		{
			AsmRegister *reg = asm_reg_by_name(&compiler.platform, expr->expr_asm_arg.reg.name);
			if (reg && !(reg->bits & address_type.ireg_bits)) RETURN_SEMA_ERROR(expr, "'%s' has the wrong size to be used in an address.", reg->name);
			break;
		}
		case ASM_ARG_REGVAR:
		case ASM_ARG_MEMADDR:
			break;
		default:
			RETURN_SEMA_ERROR(expr, "A register was expected here.");
	}
	if (!sema_check_asm_arg(context, block, instr, address_type, expr)) return false;
	*bits = expr->expr_asm_arg.kind == ASM_ARG_REG
		? arg_bits_max(expr->expr_asm_arg.reg.ref->bits, 0)
		: (int)type_bit_size(expr->type);
	return true;
}

INLINE bool asm_is_stack_pointer(Expr *expr)
{
	return expr->expr_asm_arg.kind == ASM_ARG_REG && asm_reg_is_stack_pointer(expr->expr_asm_arg.reg.ref);
}
// This is an argument [rdx + rsi * 2 + 1] etc
static inline bool sema_check_asm_arg_addr(SemaContext *context, AsmInlineBlock *block, AsmInstruction *instr, AsmArgType arg_type, Expr *expr)
{
	if (!arg_type.is_address)
	{
		RETURN_SEMA_ERROR(expr, "An address cannot appear in this slot.");
	}
	ExprAsmArg *asm_arg = &expr->expr_asm_arg;
	Expr *base = exprptr(asm_arg->base);
	int base_bits;
	if (!sema_check_asm_address_reg(context, block, instr, base, &base_bits)) return false;
	bool is_x86 = asm_target_is_x86();
	Expr *index = exprptrzero(asm_arg->idx);
	if (index)
	{
		if (asm_target_is_riscv())
		{
			RETURN_SEMA_ERROR(index, "RISC-V addresses can't have an index, only a constant offset.");
		}
		int index_bits;
		if (!sema_check_asm_address_reg(context, block, instr, index, &index_bits)) return false;
		if (base_bits != index_bits)
		{
			RETURN_SEMA_ERROR(expr, "The index register size (%d) does not match the base register size (%d).", index_bits, base_bits);
		}
		switch (asm_arg->offset_type)
		{
			case ASM_SCALE_1:
			case ASM_SCALE_2:
			case ASM_SCALE_4:
			case ASM_SCALE_8:
				break;
			case ASM_SCALE_SHL:
				// The parser places the shift in the offset
				if (asm_arg->offset < 0 || asm_arg->offset > 3) RETURN_SEMA_ERROR(expr, "The index may only be shifted by 0-3.");
				asm_arg->offset_type = ASM_SCALE_1 + (AsmOffsetType)asm_arg->offset;
				asm_arg->offset = 0;
				break;
			default:
				RETURN_SEMA_ERROR(expr, "The index can't be shifted right on this target.");
		}
		if (asm_arg->neg_idx) RETURN_SEMA_ERROR(expr, "The index can't be subtracted on this target.");
		if (is_x86 && asm_is_stack_pointer(index))
		{
			if (asm_arg->offset_type != ASM_SCALE_1 || asm_is_stack_pointer(base))
			{
				RETURN_SEMA_ERROR(index, "The stack pointer can't be used as an index.");
			}
			ExprId old_base = asm_arg->base;
			asm_arg->base = asm_arg->idx;
			asm_arg->idx = old_base;
		}
	}

	block->clobbers.memory = true;

	int64_t offset = asm_arg->offset;
	switch (compiler.platform.arch)
	{
		case ARCH_TYPE_RISCV32:
		case ARCH_TYPE_RISCV64:
			if (offset < 0 || offset > (asm_arg->neg_offset ? -INT12_MIN : INT12_MAX))
			{
				RETURN_SEMA_ERROR(expr, "RISC-V offset limited to 12-bits signed.");
			}
			break;
		case ARCH_TYPE_X86:
		case ARCH_TYPE_X86_64:
			if (offset < 0 || offset > (asm_arg->neg_offset ? -(int64_t)INT32_MIN : INT32_MAX))
			{
				RETURN_SEMA_ERROR(expr, "The offset is limited to 32 bits signed.");
			}
			break;
		default:
			if (offset && index) RETURN_SEMA_ERROR(expr, "An address can't have both an index and an offset on this target.");
			break;
	}
	return true;
}

// Check if this argument is a valid register
static inline bool sema_check_asm_arg_reg(SemaContext *context, AsmInlineBlock *block, AsmInstruction *instr, AsmArgType arg_type, Expr *expr)
{
	const char *name = expr->expr_asm_arg.reg.name;
	AsmRegister *reg = expr->expr_asm_arg.reg.ref = asm_reg_by_name(&compiler.platform, name);
	if (!reg) RETURN_SEMA_ERROR(expr, "Expected a valid register name.");
	bool is_valid = false;
	// Does the instruction allow a register of this size?
	switch (reg->type)
	{
		case ASM_REG_INT:
			is_valid = (arg_type.ireg_bits & reg->bits) != 0;
			break;
		case ASM_REG_FLOAT:
			is_valid = (arg_type.float_bits & reg->bits) != 0;
			break;
		case ASM_REG_CTRL:
			is_valid = arg_type.is_ctrl;
			break;
		case ASM_REF_FVEC:
		case ASM_REG_IVEC:
			is_valid = (arg_type.vec_bits & reg->bits) != 0;
			break;
	}
	// This could probably be improved to say what sizes are allowed.
	if (!is_valid)
	{
		RETURN_SEMA_ERROR(expr, "'%s' is not valid in this slot.", reg->name);
	}
	// If we're writing to the register, then it needs to be clobbered.
	if (arg_type.is_write)
	{
		sema_add_clobber(block, reg->clobber_index);
	}
	return true;
}

static inline ExprAsmArg *asm_reg_find_decl(ExprAsmArg **args, Decl *decl, AsmArgKind kind)
{
	FOREACH(ExprAsmArg *, val, args)
	{
		if (val->kind == kind && val->ident.ident_decl == decl) return val;
	}
	return NULL;

}
static inline void asm_reg_add_output(AsmInlineBlock *block, ExprAsmArg *arg)
{
	Decl *decl = arg->ident.ident_decl;

	// Check if this is already in the outputs
	ExprAsmArg *out = asm_reg_find_decl(block->output_vars, decl, arg->kind);
	if (out)
	{
		// Just copy
		arg->ident = out->ident;
	}
	else
	{
		// Add a new
		int out_count = vec_size(block->output_vars);
		if (out_count > 0xFFFF) error_exit("Too many output vars.");
		arg->index = out_count;
		vec_add(block->output_vars, arg);

		// Ignore for memvar
		if (arg->kind == ASM_ARG_MEMVAR) return;

		// It might be in the inputs
		ExprAsmArg *in = asm_reg_find_decl(block->input, decl, arg->kind);
		if (in)
		{
			// It is, so make the in a copy.
			in->ident.copy_output = true;
			in->index = arg->index;
		}
	}

}

static inline void asm_add_input(AsmInlineBlock *block, ExprAsmArg *arg)
{
	int in_count = vec_size(block->input);
	if (in_count > 0xFFFF) error_exit("Too many input vars.");
	arg->index = in_count;
	vec_add(block->input, arg);
}

static inline void asm_reg_add_input(AsmInlineBlock *block, ExprAsmArg *arg)
{
	Decl *decl = arg->ident.ident_decl;

	// 1. It might be an output var, if so then copy the index.
	ExprAsmArg *out = arg->kind == ASM_ARG_MEMVAR ? NULL : asm_reg_find_decl(block->output_vars, decl, arg->kind);
	if (out)
	{
		arg->ident.copy_output = true;
		out->ident.copy_output = true;
		arg->index = out->index;
		goto ADD_CLOBBER;
	}

	// 2. Look through existing inputs, if it's found then copy the index.
	ExprAsmArg *in = asm_reg_find_decl(block->input, decl, arg->kind);
	if (in)
	{
		arg->index = in->index;
	}
	else
	{
		asm_add_input(block, arg);
	}
ADD_CLOBBER:;
	FOREACH(ExprAsmArg *, val, block->output_vars) val->ident.early_clobber = true;
}

static inline bool sema_check_asm_var(SemaContext *context, AsmInlineBlock *block, AsmInstruction *instr, AsmArgType arg_type, Expr *expr)
{
	ExprAsmArg *arg = &expr->expr_asm_arg;
	const char *name = arg->ident.name;
	Decl *decl = sema_resolve_external_symbol(context, expr, name);
	if (!decl) return false;

	ASSERT(arg->kind == ASM_ARG_REGVAR);
	arg->ident.ident_decl = decl;
	bool is_write = arg_type.is_write;
	bool is_read = !arg_type.is_write || arg_type.is_readwrite;
	arg->ident.is_input = !is_write;
	decl_used(decl);
	if (is_read)
	{
		decl_read(decl);
		if (decl->var.out_param)
		{
			RETURN_SEMA_ERROR(expr, "An 'out' variable may not be read from.");
		}
		asm_reg_add_input(block, arg);
	}
	if (is_write)
	{
		decl_write(decl);
		if (decl->var.in_param)
		{
			RETURN_SEMA_ERROR(expr, "An 'in' variable may not be written to.");
		}
		asm_reg_add_output(block, arg);
	}
	Type *type = type_flatten(decl->type);
	if (type_is_pointer_type(type))
	{
		type = type_uptr->canonical;
	}
	expr->type = type;
	if (type_is_integer(type))
	{
		if (!arg_type.ireg_bits)
		{
			if (arg_type.is_address)
			{
				RETURN_SEMA_ERROR(expr, "You need to pass the variable by address.");
			}
			RETURN_SEMA_ERROR(expr, "An integer variable was not expected here.");
		}
		if (!sema_reg_int_supported_type(arg_type, type))
		{
			int bits = arg_bits_max(arg_type.ireg_bits, 0);
			ASSERT(bits);
			RETURN_SEMA_ERROR(expr, "%s is not supported in this position, convert it to a valid type, like %s.",
					   type_quoted_error_string(decl->type), type_quoted_error_string(type_int_signed_by_bitsize(bits)));
		}
		return true;
	}
	if (type_is_float(type))
	{
		if (!arg_type.float_bits)
		{
			if (arg_type.is_address) RETURN_SEMA_ERROR(expr, "You need to pass the variable by address.");
			RETURN_SEMA_ERROR(expr, "A floating point variable was not expected here.");
		}
		if (!sema_reg_float_supported_type(arg_type, type))
		{
			RETURN_SEMA_ERROR(expr, "%s is not supported in this position, convert it to a valid type.",
			                  type_quoted_error_string(decl->type));
		}
		return true;

	}
	RETURN_SEMA_ERROR(expr, "%s is not supported as an argument.", type_quoted_error_string(decl->type));
}

// This is handling [&foo]
static inline bool sema_check_asm_memvar(SemaContext *context, AsmInlineBlock *block, AsmInstruction *instr, AsmArgType arg_type, Expr *expr)
{
	ExprAsmArg *arg = &expr->expr_asm_arg;
	const char *name = arg->ident.name;
	Decl *decl = sema_resolve_external_symbol(context, expr, name);
	if (!decl) return false;
	ASSERT(arg->kind == ASM_ARG_MEMVAR);
	arg->ident.ident_decl = decl;
	bool is_write = arg_type.is_write;
	bool is_read = !arg_type.is_write || arg_type.is_readwrite;
	arg->ident.is_input = !is_write;
	decl_used(decl);
	if (is_read)
	{
		decl_read(decl);
		if (decl->var.out_param && !decl->var.in_param)
		{
			RETURN_SEMA_ERROR(expr, "An 'out' variable may not be read from.");
		}
		asm_reg_add_input(block, arg);
	}
	if (is_write)
	{
		decl_write(decl);
		if (decl->var.in_param && !decl->var.out_param)
		{
			RETURN_SEMA_ERROR(expr, "An 'in' variable may not be written to.");
		}
		asm_reg_add_output(block, arg);
	}
	if (!arg_type.is_address) RETURN_SEMA_ERROR(expr, "This slot does not accept an address.");
	return true;
}

// This is pure &foo
static inline bool sema_check_asm_arg_addrof_var(SemaContext *context, AsmInlineBlock *block, AsmInstruction *instr, AsmArgType arg_type, Expr *expr)
{
	ExprAsmArg *arg = &expr->expr_asm_arg;
	const char *name = arg->ident.name;
	Decl *decl = sema_resolve_external_symbol(context, expr, name);
	if (!decl) return false;
	ASSERT(arg->kind == ASM_ARG_MEMADDR);
	arg->ident.ident_decl = decl;
	if (arg_type.is_write || arg_type.is_readwrite)
	{
		RETURN_SEMA_ERROR(expr, "This slot is written to, you can't use an address for that, maybe you intended [&foo] or similar?");
	}
	arg->ident.is_input = true;
	decl_addr(decl);

	if (decl->var.out_param && !decl->var.in_param)
	{
		RETURN_SEMA_ERROR(expr, "An 'out' variable may not be read from.");
	}

	if (!(arg_type.ireg_bits & asm_address_bits())) RETURN_SEMA_ERROR(expr, "This slot does not accept an address.");
	expr->type = type_uptr->canonical;
	asm_reg_add_input(block, arg);

	return true;
}

static inline bool sema_check_asm_arg_value(SemaContext *context, AsmInlineBlock *block, AsmInstruction *instr, AsmArgType arg_type, Expr *expr)
{
	Expr *inner = exprptr(expr->expr_asm_arg.expr_id);
	if (!sema_analyse_expr_rvalue(context, inner)) return false;
	if (expr_is_const_int(inner)) return sema_check_asm_arg_const_int(context, instr, arg_type, expr, inner);
	if (arg_type.is_write)
	{
		RETURN_SEMA_ERROR(expr, "This position is written to, you can't use an expression for that.");
	}
	Type *type = type_flatten(inner->type);
	if (type_is_pointer_type(type)) type = type_uptr->canonical;
	if (type_is_integer(type))
	{
		if (!sema_reg_int_supported_type(arg_type, type))
		{
			RETURN_SEMA_ERROR(expr, "%s is not valid for this slot.", type_quoted_error_string(inner->type));
		}
		asm_reg_add_input(block, &expr->expr_asm_arg);
		expr->type = type;
		return true;
	}
	if (type_is_float(type))
	{
		if (!sema_reg_float_supported_type(arg_type, type))
		{
			RETURN_SEMA_ERROR(expr, "%s is not valid for this slot.", type_quoted_error_string(inner->type));
		}
		asm_reg_add_input(block, &expr->expr_asm_arg);
		expr->type = type;
		return true;
	}
	RETURN_SEMA_ERROR(expr, "%s is not valid for this slot.", type_quoted_error_string(inner->type));
}
static inline bool sema_check_asm_arg(SemaContext *context, AsmInlineBlock *block, AsmInstruction *instr, AsmArgType arg_type, Expr *expr)
{
	expr->expr_asm_arg.resolved = true;
	switch (expr->expr_asm_arg.kind)
	{
		case ASM_ARG_INT:
			UNREACHABLE
		case ASM_ARG_REG:
			return sema_check_asm_arg_reg(context, block, instr, arg_type, expr);
		case ASM_ARG_ADDR:
			return sema_check_asm_arg_addr(context, block, instr, arg_type, expr);
		case ASM_ARG_VALUE:
			return sema_check_asm_arg_value(context, block, instr, arg_type, expr);
		case ASM_ARG_REGVAR:
			return sema_check_asm_var(context, block, instr, arg_type, expr);
		case ASM_ARG_MEMVAR:
			return sema_check_asm_memvar(context, block, instr, arg_type, expr);
		case ASM_ARG_MEMADDR:
			return sema_check_asm_arg_addrof_var(context, block, instr, arg_type, expr);
	}
	UNREACHABLE
}

static inline bool sema_analyse_asm_label(SemaContext *context, AsmInlineBlock *block, Ast *label)
{
	FOREACH(Ast *, other, block->labels)
	{
		if (other->asm_label != label->asm_label) continue;
		SEMA_ERROR(label, "Duplicate ASM label '%s'.", label->asm_label);
		SEMA_NOTE(other, "The previous definition was here.");
		return false;
	}
	vec_add(block->labels, label);
	return true;
}

bool sema_analyse_asm_block(SemaContext *context, Ast *stmt)
{
	AsmInlineBlock *block = stmt->asm_block_stmt.block;
	if (stmt->asm_block_stmt.is_volatile) block->clobbers.memory = true;

	for (AstId id = block->asm_stmt; id; id = astptr(id)->next)
	{
		Ast *ast = astptr(id);
		if (ast->ast_kind == AST_ASM_LABEL)
		{
			if (!sema_analyse_asm_label(context, block, ast)) return false;
			continue;
		}
		if (!sema_analyse_asm_instruction(context, block, ast)) return false;
	}
	return true;
}

// The first register decides if an AArch64 instruction is 32 or 64 bits.
static bool sema_check_asm_aarch64_imm(SemaContext *context, AsmInstruction *instr, Expr **args)
{
	if (!args) return true;
	Expr *first = args[0];
	switch (first->expr_asm_arg.kind)
	{
		case ASM_ARG_REG:
			if (first->expr_asm_arg.reg.ref->bits != ARG_BITS_32) return true;
			break;
		case ASM_ARG_REGVAR:
		case ASM_ARG_VALUE:
			if (type_bit_size(type_flatten(first->type)) != 32) return true;
			break;
		default:
			return true;
	}
	FOREACH(Expr *, arg, args)
	{
		ExprAsmArg *imm = &arg->expr_asm_arg;
		if (imm->kind != ASM_ARG_INT) continue;
		if (imm->is_neg ? (int64_t)imm->value >= INT32_MIN : imm->value <= UINT32_MAX) continue;
		RETURN_SEMA_ERROR(arg, "'%s' expected %s limited to 32 bits.", instr->name, type_quoted_error_string(imm->is_neg ? type_int : type_uint));
	}
	return true;
}

static inline bool sema_analyse_asm_instruction(SemaContext *context, AsmInlineBlock *block, Ast *asm_stmt)
{
	AsmInstruction *instr = asm_instr_by_name(asm_stmt->asm_stmt.instruction);
	if (!instr) RETURN_SEMA_ERROR(asm_stmt, "Unknown instruction for the current target.");

	// Check arguments
	Expr **args = asm_stmt->asm_stmt.args;
	int expected_params = instr->param_count;
	int arg_count = vec_size(args);
	if (expected_params != arg_count)
	{
		RETURN_SEMA_ERROR(asm_stmt, "Too %s arguments to instruction '%s', expected %d.",
						  expected_params > arg_count ? "few" : "many",
						  instr->name, expected_params);
	}

	// Sema check each argument.
	bool memory_operands = false;
	for (int i = arg_count; i > 0; i--)
	{
		Expr *arg = args[i - 1];
		if (!sema_check_asm_arg(context, block, instr, instr->param[i - 1], arg)) return false;
		if (arg->expr_asm_arg.kind != ASM_ARG_ADDR && arg->expr_asm_arg.kind != ASM_ARG_MEMVAR) continue;
		if (memory_operands) RETURN_SEMA_ERROR(arg, "'%s' can only have a single memory operand.", instr->name);
		memory_operands = true;
	}

	if (asm_target_is_aarch64() && !sema_check_asm_aarch64_imm(context, instr, args)) return false;

	// Add clobbers
	sema_add_clobbers(block, &instr->mask);
	return true;
}
