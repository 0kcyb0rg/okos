    .set noreorder
    .section .text.start
    .globl _start
_start:
    la    $sp, 0x801FFF00
    jal   main
    nop
1:  b     1b
    nop
    .text
    .globl InitPad
InitPad:  li $t2, 0xB0
    jr    $t2
    li    $t1, 0x12
    .globl StartPad
StartPad: li $t2, 0xB0
    jr    $t2
    li    $t1, 0x13
    .globl ChangeClearPad
ChangeClearPad: li $t2, 0xB0
    jr    $t2
    li    $t1, 0x5B
    .globl ExitCritical
ExitCritical:
    li    $a0, 2
    syscall 0
    jr    $ra
    nop
