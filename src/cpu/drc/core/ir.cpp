#include "ir.h"

#include <cstdio>

namespace drc {

const char* op_name(Op op)
{
	static const char* const names[] = {
		"const", "getreg", "setreg",
		"add", "sub", "mul", "and", "or", "xor", "shl", "shr", "sar", "rol", "ror",
		"not", "neg",
		"zext", "sext", "trunc",
		"cmp.eq", "cmp.ne", "cmp.ult", "cmp.ule", "cmp.slt", "cmp.sle",
		"ovf.add", "ovf.sub",
		"select",
		"load", "store",
		"call",
		"exit", "exit.if",
		"fadd", "fsub", "fmul", "fdiv", "fsqrt",
		"fcmp.eq", "fcmp.lt", "fcmp.le", "fcmp.uno",
		"fext", "frnd", "sitof", "ftosi",
		"hload", "hstore",
		"vconst", "vsplat", "vextract", "vinsert",
		"vadd", "vsub", "vmul", "vmulhi", "vand", "vor", "vxor", "vandnot",
		"vshli", "vshri", "vsari", "vshl", "vshr", "vsar",
		"vcmp.eq", "vcmp.gt", "vselect",
		"vfadd", "vfsub", "vfmul", "vfdiv", "vfcmp.eq", "vfcmp.lt", "vfcmp.le", "vfcmp.uno",
		"vi32tof32", "vf32toi32", "vf64tof32", "vf32tof64",
		"vzip.lo", "vzip.hi", "vunzip.lo", "vunzip.hi", "vnarrow", "vwiden.lo", "vwiden.hi",
		"vmaskbits", "vanytrue", "vgather",
	};
	DRC_STATIC_ASSERT(sizeof(names) / sizeof(names[0]) == size_t(Op::Count), "op_name table out of date");
	return names[size_t(op)];
}

static const char* type_name(Type t)
{
	switch (t) {
		case Type::I1:  return "i1";
		case Type::I8:  return "i8";
		case Type::I16: return "i16";
		case Type::I32: return "i32";
		case Type::I64: return "i64";
		case Type::V128: return "v128";
	}
	return "?";
}

static const char* lanes_name(Lanes l)
{
	switch (l) {
		case Lanes::I8x16: return "i8x16";
		case Lanes::I16x8: return "i16x8";
		case Lanes::I32x4: return "i32x4";
		case Lanes::I64x2: return "i64x2";
		case Lanes::F32x4: return "f32x4";
		case Lanes::F64x2: return "f64x2";
	}
	return "?";
}

// a vector operation's lanes and operands
static void dump_vector(char* p, size_t left, const Inst& in, const Block& block)
{
	const char* ln = lanes_name(Lanes::E(in.flags));
	switch (in.op) {
		case Op::VConst: {
			const V128& k = block.vconsts[in.c];
			snprintf(p, left, " 0x%016llx%016llx", (unsigned long long)k.hi, (unsigned long long)k.lo);
			break;
		}
		case Op::VSelect:
			snprintf(p, left, " %%%u ? %%%u : %%%u", in.a, in.b, in.c);
			break;
		case Op::VExtract: case Op::VShlI: case Op::VShrI: case Op::VSarI:
		case Op::VF32ToI32: case Op::VWidenLo: case Op::VWidenHi:
			snprintf(p, left, " %s %%%u, %u", ln, in.a, in.c);
			break;
		case Op::VInsert: case Op::VMulHi: case Op::VNarrow:
			snprintf(p, left, " %s %%%u, %%%u, %u", ln, in.a, in.b, in.c);
			break;
		default:
			if (operand_shape(in.op) == Operands::A)
				snprintf(p, left, " %s %%%u", ln, in.a);
			else
				snprintf(p, left, " %s %%%u, %%%u", ln, in.a, in.b);
			break;
	}
}

static bool has_result(const Inst& in, const Env& env)
{
	switch (in.op) {
		case Op::SetReg: case Op::Store: case Op::Exit: case Op::ExitIf:
			return false;
		case Op::Call:
			return env.helpers[in.c].has_result;
		default:
			return true;
	}
}

std::string dump(const Block& block, const Env& env)
{
	std::string out;
	char line[256];

	snprintf(line, sizeof(line), "block %08x  insns=%u  ir=%u\n", block.guest_pc, block.guest_insns, unsigned(block.insts.size()));
	out += line;

	for (size_t i = 0; i < block.insts.size(); i++) {
		const Inst& in = block.insts[i];
		int n = 0;
		if (has_result(in, env))
			n = snprintf(line, sizeof(line), "  %%%-4u = %-8s %-4s", unsigned(i), op_name(in.op), type_name(in.type));
		else
			n = snprintf(line, sizeof(line), "          %-8s %-4s", op_name(in.op), type_name(in.type));

		char* p = line + n;
		size_t left = sizeof(line) - n;
		if (is_vector_op(in.op)) {
			dump_vector(p, left, in, block);
			out += line;
			out += '\n';
			continue;
		}
		switch (in.op) {
			case Op::Const:
				snprintf(p, left, " 0x%llx", (unsigned long long)in.imm());
				break;
			case Op::GetReg:
				snprintf(p, left, " %s", env.slots[in.c].name);
				break;
			case Op::SetReg:
				snprintf(p, left, " %s, %%%u", env.slots[in.c].name, in.a);
				break;
			case Op::Not: case Op::Neg: case Op::Zext: case Op::Sext: case Op::Trunc:
			case Op::FSqrt: case Op::FExt: case Op::FRnd: case Op::SIToF:
				snprintf(p, left, " %%%u", in.a);
				break;
			case Op::FToSI:
				snprintf(p, left, " %%%u%s", in.a, in.c ? " (trunc)" : "");
				break;
			case Op::ExitIf:
				if (in.flags & kExitKnown)
					snprintf(p, left, " %%%u -> %08x (table)", in.a, in.c);
				else if (in.flags & kExitIndirect)
					snprintf(p, left, " %%%u -> [pc]", in.a);
				else if (in.flags & kExitLinkable)
					snprintf(p, left, " %%%u -> %08x", in.a, in.c);
				else
					snprintf(p, left, " %%%u", in.a);
				break;
			case Op::Select:
				snprintf(p, left, " %%%u ? %%%u : %%%u", in.a, in.b, in.c);
				break;
			case Op::Load:
				snprintf(p, left, " %s[%%%u]", env.spaces[in.c].name, in.a);
				break;
			case Op::HLoad:
				snprintf(p, left, " [%%%u]%s", in.a, in.type == Type::V128 && in.flags ? " (64 bits)" : "");
				break;
			case Op::HStore:
				snprintf(p, left, " [%%%u], %%%u%s", in.a, in.b, in.type == Type::V128 && in.flags ? " (64 bits)" : "");
				break;
			case Op::Store:
				snprintf(p, left, " %s[%%%u], %%%u", env.spaces[in.c].name, in.a, in.b);
				break;
			case Op::Call: {
				int k = snprintf(p, left, " %s(", env.helpers[in.c].name);
				for (u32 j = 0; j < in.b && k > 0 && size_t(k) < left; j++)
					k += snprintf(p + k, left - k, j ? ", %%%u" : "%%%u", block.args[in.a + j]);
				if (k > 0 && size_t(k) < left)
					snprintf(p + k, left - k, ")");
				break;
			}
			case Op::Exit:
				if (in.flags & kExitKnown)
					snprintf(p, left, " -> %08x (table)", in.c);
				else if (in.flags & kExitLinkable)
					snprintf(p, left, " -> %08x", in.c);
				else if (in.flags & kExitIndirect)
					snprintf(p, left, " -> [%s]", env.jump.pc_slot < env.slots.size() ? env.slots[env.jump.pc_slot].name : "?");
				else
					*p = 0;
				break;
			default:
				snprintf(p, left, " %%%u, %%%u", in.a, in.b);
				break;
		}
		out += line;
		out += '\n';
	}
	return out;
}

} // namespace drc
