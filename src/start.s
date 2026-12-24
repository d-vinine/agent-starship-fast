.global _start
_start:
    xor %rbp, %rbp
    mov %rsp, %rdi
    and $-16, %rsp
    call cmain
    mov %rax, %rdi
    mov $231, %rax
    syscall
