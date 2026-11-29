.text
.globl _FFVRCameraHook
_FFVRCameraHook:
    pushfl
    pushal
    movl %esp, %eax
    // Preserve x87/SSE state too: the interrupted game owns these registers.
    subl $528, %esp
    andl $-16, %esp
    fxsave (%esp)
    fninit
    movl %eax, 512(%esp)
    subl $12, %esp
    pushl %eax
    call _FFVRCameraApply
    addl $16, %esp
    fxrstor (%esp)
    movl 512(%esp), %esp
    popal
    popfl
    jmp *_FFVRCameraTrampoline
