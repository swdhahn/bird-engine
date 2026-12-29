// Compiled on macOS only.
//
// The headers of the C++ library define the types of these exceptions weakly in
// every library, and macOS then uses one definition for the whole process: the
// first that is not weak. libdart_dll has such definitions, of its own copy of the
// C++ runtime, which no catch block outside it recognizes. Bird_core is loaded
// before it, so the definitions here are used instead.
//
// Each holds the vtable of a type with one base, its name and that base.

#define BIRD_LOGIC_ERROR(symbol, name)                            \
	__asm__(".section __DATA_CONST,__const\n"                     \
			".globl " symbol "\n"                                 \
			".p2align 3\n" symbol ":\n"                           \
			".quad __ZTVN10__cxxabiv120__si_class_type_infoE+16\n" \
			".quad L_bird_name_" name "\n"                        \
			".quad __ZTISt11logic_error\n"                        \
			".section __TEXT,__cstring,cstring_literals\n"        \
			"L_bird_name_" name ": .asciz \"" name "\"\n"         \
			".text\n")

BIRD_LOGIC_ERROR("__ZTISt16invalid_argument", "St16invalid_argument");
BIRD_LOGIC_ERROR("__ZTISt12out_of_range", "St12out_of_range");
BIRD_LOGIC_ERROR("__ZTISt12length_error", "St12length_error");
