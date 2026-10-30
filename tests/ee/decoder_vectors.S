# One instruction per line. scripts/gen-decoder-vectors assembles this with the real toolchain and
# records each encoding with the mnemonic on its line, so the decoder is checked independently of
# anything written by hand. Regenerate tests/ee/decoder_vectors.inc after changing this file.

    .set noreorder
    .set nomacro
    .set noat
    sll $3, $4, 5
    srl $3, $4, 5
    sra $3, $4, 5
    sllv $3, $4, $5
    srlv $3, $4, $5
    srav $3, $4, $5
    jr $3
    jalr $4, $3
    movz $3, $4, $5
    movn $3, $4, $5
    syscall
    break
    sync
    mfhi $3
    mthi $3
    mflo $3
    mtlo $3
    dsllv $3, $4, $5
    dsrlv $3, $4, $5
    dsrav $3, $4, $5
    mult $3, $4, $5
    multu $3, $4, $5
    div $0, $4, $5
    divu $0, $4, $5
    add $3, $4, $5
    addu $3, $4, $5
    sub $3, $4, $5
    subu $3, $4, $5
    and $3, $4, $5
    or $3, $4, $5
    xor $3, $4, $5
    nor $3, $4, $5
    mfsa $3
    mtsa $3
    slt $3, $4, $5
    sltu $3, $4, $5
    dadd $3, $4, $5
    daddu $3, $4, $5
    dsub $3, $4, $5
    dsubu $3, $4, $5
    tge $3, $4
    tgeu $3, $4
    tlt $3, $4
    tltu $3, $4
    teq $3, $4
    tne $3, $4
    dsll $3, $4, 5
    dsrl $3, $4, 5
    dsra $3, $4, 5
    dsll32 $3, $4, 5
    dsrl32 $3, $4, 5
    dsra32 $3, $4, 5
    bltz $3, .
    bgez $3, .
    bltzl $3, .
    bgezl $3, .
    tgei $3, 5
    tgeiu $3, 5
    tlti $3, 5
    tltiu $3, 5
    teqi $3, 5
    tnei $3, 5
    bltzal $3, .
    bgezal $3, .
    bltzall $3, .
    bgezall $3, .
    mtsab $3, 5
    mtsah $3, 5
    j 0x100
    jal 0x100
    beq $3, $4, .
    bne $3, $4, .
    blez $3, .
    bgtz $3, .
    addi $3, $4, 5
    addiu $3, $4, 5
    slti $3, $4, 5
    sltiu $3, $4, 5
    andi $3, $4, 5
    ori $3, $4, 5
    xori $3, $4, 5
    lui $3, 5
    beql $3, $4, .
    bnel $3, $4, .
    blezl $3, .
    bgtzl $3, .
    daddi $3, $4, 5
    daddiu $3, $4, 5
    ldl $3, 0($4)
    ldr $3, 0($4)
    lq $3, 0($4)
    sq $3, 0($4)
    lb $3, 0($4)
    lh $3, 0($4)
    lwl $3, 0($4)
    lw $3, 0($4)
    lbu $3, 0($4)
    lhu $3, 0($4)
    lwr $3, 0($4)
    lwu $3, 0($4)
    sb $3, 0($4)
    sh $3, 0($4)
    swl $3, 0($4)
    sw $3, 0($4)
    sdl $3, 0($4)
    sdr $3, 0($4)
    swr $3, 0($4)
    cache 0, 0($4)
    pref 0, 0($4)
    ld $3, 0($4)
    sd $3, 0($4)
    pcpyld $3, $4, $5
