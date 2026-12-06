MATH_ROOT := ../../../.deps/nano-openlibm
SRCS += $(addprefix $(MATH_ROOT)/src/,$(addsuffix .c,$(MATH_FUNCS)))
EXTRA_CFLAGS += -I$(MATH_ROOT)/include -I$(MATH_ROOT)/src -I$(MATH_ROOT)/arm
