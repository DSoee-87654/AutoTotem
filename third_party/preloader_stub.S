/* Link-time stand-in for the launcher's libpreloader.so: the names LiveReroll imports, no code.
   tests/check_package.py compares them with the real library. */
.macro export name
    .globl \name
    .type \name, %function
\name:
.endm
.text
export _ZN2pl6memory4hookEPvS1_PS1_NS0_12HookPriorityE
export _ZN2pl6memory6unhookEPvS1_
export _ZN2pl5input19registerKeyCallbackENSt6__ndk18functionIFbRKNS0_8KeyEventEEEE
export _ZN2pl7modmenu14registerModuleERKNS0_10ModuleInfoE
export _ZN2pl7modmenu16unregisterModuleENSt6__ndk117basic_string_viewIcNS1_11char_traitsIcEEEE
export _ZN2pl7modmenu19setConfigSchemaJsonENSt6__ndk117basic_string_viewIcNS1_11char_traitsIcEEEES5_
    ret
