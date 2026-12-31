// x86_64 startup, guest entry jump, and rt_sigreturn trampoline.
.text
.global rt_entry
rt_entry:
  ret

.global _start
_start:
  xor %rbp, %rbp
  mov %rsp, %rdi        // sp -> argc, argv, envp, auxv
  and $-16, %rsp        // 16-byte align stack for System V ABI
  call rt_main
  ud2

// rt_jump(u64 sp [%rdi], u64 pc [%rsi])
.global rt_jump
rt_jump:
  mov %rdi, %rsp
  mov %rsi, %r11
  xor %rax, %rax
  xor %rbx, %rbx
  xor %rcx, %rcx
  xor %rdx, %rdx
  xor %rbp, %rbp
  xor %rdi, %rdi
  xor %rsi, %rsi
  xor %r8,  %r8
  xor %r9,  %r9
  xor %r10, %r10
  xor %r12, %r12
  xor %r13, %r13
  xor %r14, %r14
  xor %r15, %r15
  jmp *%r11

.global rt_sigreturn
rt_sigreturn:
  mov $15, %rax         // __NR_rt_sigreturn on x86_64
  syscall
