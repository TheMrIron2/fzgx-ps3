// A plugin for ps3dev's PPU GCC, which needs no patch: 4-byte pointers with 64-bit registers and the PS3's calls.
//   -fplugin=ptr4.so                every pointer type has 4 bytes, as __attribute__((mode(SI))) gives one of them
//   -fplugin-arg-ptr4-long          long has 4 bytes too, and with it size_t
//   -fplugin-arg-ptr4-fuse          a product and a sum within one expression are fused, but not across statements: what
//                                   -ffp-contract=on means. GCC 13 takes that for "off", which is the option to give here.
//                                   A later -fplugin-arg-ptr4-fuse=off undoes it
// "make PTR4=1" in ps3/ builds and uses it; test.c is its test. It needs g++ and a GCC that can load plugins.
// The code is right for lv2, which runs programs in the CPU's 64-bit mode. That of -m32 is not (docs/PSL1GHT-fixes.md).
#include "gcc-plugin.h"
#include "plugin-version.h"
#include "tree.h"
#include "stringpool.h"
#include "attribs.h"
#include "target.h"
#include "stor-layout.h"
#include "fold-const.h"
#include "rtl.h"
#include "rtl-iter.h"
#include "memmodel.h"
#include "emit-rtl.h"
#include "expr.h"
#include "function.h"
#include "tree-pass.h"
#include "context.h"
#include "internal-fn.h"
#include "c-family/c-common.h"

int plugin_is_GPL_compatible;

static bool long4, fuse;

// Sizes -----------------------------------------------------------------------------------------------------------

static scalar_int_mode four_bytes(addr_space_t)
{
    return SImode;
}

static void narrow(tree type)
{
    bool uns = TYPE_UNSIGNED(type);
    for (tree v = TYPE_MAIN_VARIANT(type); v; v = TYPE_NEXT_VARIANT(v)) {
        TYPE_PRECISION(v) = 32;
        SET_TYPE_MODE(v, SImode);
        TYPE_SIZE(v) = bitsize_int(32);
        TYPE_SIZE_UNIT(v) = size_int(4);
        SET_TYPE_ALIGN(v, 32);
        TYPE_MIN_VALUE(v) = wide_int_to_tree(type, wi::min_value(32, uns ? UNSIGNED : SIGNED));
        TYPE_MAX_VALUE(v) = wide_int_to_tree(type, wi::max_value(32, uns ? UNSIGNED : SIGNED));
    }
}

// The names of the types of GCC's own functions. The types cannot tell: size_t, unsigned long and the 64-bit integers of
// the atomic functions are all one node.
static const struct { int fn; const char* type; } fn_types[] = {
#undef DEF_BUILTIN
#define DEF_BUILTIN(ENUM, NAME, CLASS, TYPE, LIBTYPE, BOTH_P, FALLBACK_P, NONANSI_P, ATTRS, IMPLICIT, COND) {(int) ENUM, #TYPE},
#include "builtins.def"
#undef DEF_BUILTIN
};

static bool has_unsigned_long(tree type)
{
    if (TREE_TYPE(type) == long_unsigned_type_node) return true;
    for (tree a = TYPE_ARG_TYPES(type); a; a = TREE_CHAIN(a))
        if (TREE_VALUE(a) == long_unsigned_type_node) return true;
    return false;
}

// Puts a type for unsigned long in the result and parameters of a function type.
static void retype(tree type, tree to)
{
    if (TREE_TYPE(type) == long_unsigned_type_node) TREE_TYPE(type) = to;
    for (tree a = TYPE_ARG_TYPES(type); a; a = TREE_CHAIN(a))
        if (TREE_VALUE(a) == long_unsigned_type_node) TREE_VALUE(a) = to;
}

// The same type for this function alone.
static tree own_type(tree fn)
{
    tree type = build_distinct_type_copy(TREE_TYPE(fn)), args = NULL_TREE, end = NULL_TREE;
    for (tree a = TYPE_ARG_TYPES(type); a; a = TREE_CHAIN(a)) {
        if (a == void_list_node) {  // no more arguments: this very node says so
            end = a;
            break;
        }
        args = tree_cons(TREE_PURPOSE(a), TREE_VALUE(a), args);
    }
    TYPE_ARG_TYPES(type) = args ? chainon(nreverse(args), end) : end;
    return TREE_TYPE(fn) = type;
}

// Without the 4-byte long: size_t is unsigned int, also in what GCC knows of memcpy and the like, or it would not take the
// headers' functions for those, and call them for 4 bytes. __SIZE_TYPE__ is for the command line, as GCC defines it after
// this. With it: what has 64 bits by its name, as __atomic_load_8 and __builtin_bswap64, keeps them.
static void retype_functions()
{
    // First those that keep an unsigned long, as they may share the type of one that does not.
    for (const auto& f : fn_types) {
        tree fn = builtin_info[f.fn].decl;
        if (!fn || TREE_CODE(TREE_TYPE(fn)) != FUNCTION_TYPE || strstr(f.type, "_SIZE") || !has_unsigned_long(TREE_TYPE(fn))) continue;
        tree type = own_type(fn);
        if (long4 && (strstr(f.type, "_I8") || strstr(f.type, "_UINT64"))) retype(type, long_long_unsigned_type_node);
    }
    if (long4) return;
    // In place: "memcpy" is a function besides "__builtin_memcpy", which a plugin cannot reach but by the type they share.
    for (const auto& f : fn_types) {
        tree fn = builtin_info[f.fn].decl;
        if (fn && TREE_CODE(TREE_TYPE(fn)) == FUNCTION_TYPE && strstr(f.type, "_SIZE")) retype(TREE_TYPE(fn), unsigned_type_node);
    }
}

static void start_unit(void*, void*)
{
    static bool done;
    if (done) return;
    done = true;
    // For the passes that make pointer types themselves. The target keeps its own size, for the tables of functions.
    ptr_mode = SImode;
    // Address arithmetic wraps at 4 GB, as the pointers do.
    narrow(sizetype);
    narrow(ssizetype);
    retype_functions();
    if (long4) {
        if (uint64_type_node == long_unsigned_type_node) uint64_type_node = long_long_unsigned_type_node;
        narrow(long_integer_type_node);
        narrow(long_unsigned_type_node);
    } else {
        size_type_node = unsigned_type_node;
    }
}

// Addresses of variables ------------------------------------------------------------------------------------------

// No instruction puts one into a 4-byte register, and GCC does not expect a program to ask for it: load the whole
// address, and take its low part.
static rtx whole(rtx x)
{
    switch (GET_CODE(x)) {
    case SYMBOL_REF:
        x = shallow_copy_rtx(x);
        PUT_MODE(x, DImode);
        return x;
    case LABEL_REF:
        return gen_rtx_LABEL_REF(DImode, label_ref_label(x));
    case CONST:
        return gen_rtx_CONST(DImode, whole(XEXP(x, 0)));
    case PLUS:
        return gen_rtx_PLUS(DImode, whole(XEXP(x, 0)), XEXP(x, 1));
    default:
        return x;
    }
}

// A thread's variable: the steps to its address are there already, on whole registers, but with the 4-byte name.
static void whole_thread_variables(rtx_insn* insn)
{
    subrtx_var_iterator::array_type array;
    FOR_EACH_SUBRTX_VAR(iter, array, PATTERN(insn), ALL) {
        rtx x = *iter;
        if (GET_CODE(x) != UNSPEC || GET_MODE(x) != DImode) continue;
        for (int i = 0; i < XVECLEN(x, 0); i++) {
            rtx op = XVECEXP(x, 0, i);
            if (CONSTANT_P(op) && GET_MODE(op) == SImode) XVECEXP(x, 0, i) = whole(op);
        }
    }
}

static const pass_data addresses_data = { RTL_PASS, "ptr4", OPTGROUP_NONE, TV_NONE, PROP_rtl, 0, 0, 0, 0 };

struct Addresses : rtl_opt_pass {
    Addresses() : rtl_opt_pass(addresses_data, g) {}

    unsigned execute(function*) override
    {
        rtx_insn* next;
        for (rtx_insn* insn = get_insns(); insn; insn = next) {
            next = NEXT_INSN(insn);
            if (!INSN_P(insn)) continue;
            whole_thread_variables(insn);
            rtx set = single_set(insn);
            if (set && GET_MODE(SET_DEST(set)) == SImode && REG_P(SET_SRC(set)) && GET_MODE(SET_SRC(set)) == DImode) {
                SET_SRC(set) = gen_lowpart(SImode, SET_SRC(set));
                continue;
            }
            if (!set || GET_MODE(SET_DEST(set)) != SImode || !CONSTANT_P(SET_SRC(set)) || CONST_INT_P(SET_SRC(set)) ||
                GET_CODE(SET_SRC(set)) == HIGH)
                continue;
            start_sequence();
            rtx address = gen_reg_rtx(DImode);
            emit_move_insn(address, whole(SET_SRC(set)));
            emit_move_insn(SET_DEST(set), gen_lowpart(SImode, address));
            rtx_insn* seq = get_insns();
            end_sequence();
            emit_insn_before(seq, insn);
            delete_insn(insn);
        }
        return 0;
    }
};

// Fused multiply-add ----------------------------------------------------------------------------------------------

typedef hash_map<tree, tree> Done;

static bool supported(internal_fn fn, tree type)
{
    return direct_internal_fn_supported_p(fn, type, OPTIMIZE_FOR_BOTH);
}

// Without conversions between names of one type, which the front end puts around a product of operands with a typedef.
static tree* bare(tree* p)
{
    while (TREE_CODE(*p) == NOP_EXPR &&
           TYPE_MAIN_VARIANT(TREE_TYPE(*p)) == TYPE_MAIN_VARIANT(TREE_TYPE(TREE_OPERAND(*p, 0))))
        p = &TREE_OPERAND(*p, 0);
    return p;
}

// +-(a * b) +- c in one instruction, or null.
static tree fused(tree e)
{
    tree type = TREE_TYPE(e);
    if (!SCALAR_FLOAT_TYPE_P(type) || !supported(IFN_FMA, type)) return NULL_TREE;
    bool neg_mul = false, neg_add = TREE_CODE(e) == MINUS_EXPR;
    tree* mul = bare(&TREE_OPERAND(e, 0));
    tree* add = bare(&TREE_OPERAND(e, 1));
    if (TREE_CODE(*mul) != MULT_EXPR &&
        !(TREE_CODE(*mul) == NEGATE_EXPR && TREE_CODE(*bare(&TREE_OPERAND(*mul, 0))) == MULT_EXPR)) {
        std::swap(mul, add);
        std::swap(neg_mul, neg_add);
    }
    if (TREE_CODE(*mul) == NEGATE_EXPR) {
        mul = bare(&TREE_OPERAND(*mul, 0));
        neg_mul = !neg_mul;
    }
    if (TREE_CODE(*mul) != MULT_EXPR) return NULL_TREE;
    tree a = TREE_OPERAND(*mul, 0), b = TREE_OPERAND(*mul, 1), c = *add;
    internal_fn fn = IFN_FMA;
    if (neg_mul) {
        if (supported(IFN_FNMA, type)) fn = IFN_FNMA;
        else a = build1(NEGATE_EXPR, type, a);
    }
    if (neg_add) {
        internal_fn sub = fn == IFN_FMA ? IFN_FMS : IFN_FNMS;
        if (supported(sub, type)) fn = sub;
        else c = build1(NEGATE_EXPR, type, c);
    }
    return build_call_expr_internal_loc(EXPR_LOCATION(e), fn, type, 3, a, b, c);
}

// "s += *a++ * *b++": the front end works out the product first, for its side effects. Its operands will do.
static void split_product(tree compound)
{
    tree saved = TREE_OPERAND(compound, 0), assign = TREE_OPERAND(compound, 1);
    if (TREE_CODE(saved) != SAVE_EXPR || TREE_CODE(TREE_OPERAND(saved, 0)) != MULT_EXPR ||
        !SCALAR_FLOAT_TYPE_P(TREE_TYPE(saved)) || TREE_CODE(assign) != MODIFY_EXPR)
        return;
    tree sum = TREE_OPERAND(assign, 1);
    while (CONVERT_EXPR_P(sum)) sum = TREE_OPERAND(sum, 0);
    if (TREE_CODE(sum) != PLUS_EXPR && TREE_CODE(sum) != MINUS_EXPR) return;
    tree* use = bare(&TREE_OPERAND(sum, 0));
    if (*use != saved) use = bare(&TREE_OPERAND(sum, 1));
    if (*use != saved) return;
    tree mul = TREE_OPERAND(saved, 0);
    tree a = save_expr(TREE_OPERAND(mul, 0)), b = save_expr(TREE_OPERAND(mul, 1));
    *use = build2_loc(EXPR_LOCATION(mul), MULT_EXPR, TREE_TYPE(mul), a, b);
    TREE_OPERAND(compound, 0) = build2(COMPOUND_EXPR, TREE_TYPE(b), a, b);
}

static tree visit(tree* p, int* walk_subtrees, void* data)
{
    Done* done = (Done*) data;
    if (TYPE_P(*p) || DECL_P(*p)) {
        *walk_subtrees = 0;
        return NULL_TREE;
    }
    if (tree* seen = done->get(*p)) {
        *p = *seen;
        *walk_subtrees = 0;
        return NULL_TREE;
    }
    tree old = *p;
    if (TREE_CODE(old) == COMPOUND_EXPR) split_product(old);
    if (TREE_CODE(old) == PLUS_EXPR || TREE_CODE(old) == MINUS_EXPR)
        if (tree f = fused(old)) {
            done->put(f, f);
            *p = f;
        }
    if (EXPR_P(old)) done->put(old, *p);
    return NULL_TREE;
}

static void fuse_function(void* event, void*)
{
    tree fn = (tree) event;
    if (TREE_CODE(fn) != FUNCTION_DECL || !DECL_SAVED_TREE(fn)) return;
    Done done;
    walk_tree(&DECL_SAVED_TREE(fn), visit, &done, NULL);
}

int plugin_init(plugin_name_args* args, plugin_gcc_version* version)
{
    if (strcmp(version->basever, gcc_version.basever)) {
        fprintf(stderr, "ptr4: made for GCC %s, and this is %s\n", gcc_version.basever, version->basever);
        return 1;
    }
    for (int i = 0; i < args->argc; i++) {
        if (!strcmp(args->argv[i].key, "long")) long4 = true;
        else if (!strcmp(args->argv[i].key, "fuse")) fuse = !args->argv[i].value || strcmp(args->argv[i].value, "off");
        else {
            fprintf(stderr, "ptr4: no option \"%s\"\n", args->argv[i].key);
            return 1;
        }
    }
    targetm.addr_space.pointer_mode = four_bytes;
    register_callback(args->base_name, PLUGIN_START_UNIT, start_unit, 0);
    if (fuse) register_callback(args->base_name, PLUGIN_PRE_GENERICIZE, fuse_function, 0);
    register_pass_info pass = { new Addresses, "expand", 1, PASS_POS_INSERT_AFTER };
    register_callback(args->base_name, PLUGIN_PASS_MANAGER_SETUP, 0, &pass);
    return 0;
}
