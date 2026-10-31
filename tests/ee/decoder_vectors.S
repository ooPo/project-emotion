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
    madd $3, $4, $5
    maddu $3, $4, $5
    plzcw $3, $4
    mfhi1 $3
    mthi1 $4
    mflo1 $3
    mtlo1 $4
    mult1 $3, $4, $5
    multu1 $3, $4, $5
    div1 $0, $4, $5
    divu1 $0, $4, $5
    madd1 $3, $4, $5
    maddu1 $3, $4, $5
    psllh $3, $5, 3
    psrlh $3, $5, 3
    psrah $3, $5, 3
    psllw $3, $5, 3
    psrlw $3, $5, 3
    psraw $3, $5, 3
    paddw $3, $4, $5
    psubw $3, $4, $5
    pcgtw $3, $4, $5
    pmaxw $3, $4, $5
    paddh $3, $4, $5
    psubh $3, $4, $5
    pcgth $3, $4, $5
    pmaxh $3, $4, $5
    paddb $3, $4, $5
    psubb $3, $4, $5
    pcgtb $3, $4, $5
    paddsw $3, $4, $5
    psubsw $3, $4, $5
    pextlw $3, $4, $5
    ppacw $3, $4, $5
    paddsh $3, $4, $5
    psubsh $3, $4, $5
    pextlh $3, $4, $5
    ppach $3, $4, $5
    paddsb $3, $4, $5
    psubsb $3, $4, $5
    pextlb $3, $4, $5
    ppacb $3, $4, $5
    pext5 $3, $5
    ppac5 $3, $5
    pabsw $3, $5
    pceqw $3, $4, $5
    pminw $3, $4, $5
    padsbh $3, $4, $5
    pabsh $3, $5
    pceqh $3, $4, $5
    pminh $3, $4, $5
    pceqb $3, $4, $5
    padduw $3, $4, $5
    psubuw $3, $4, $5
    pextuw $3, $4, $5
    padduh $3, $4, $5
    psubuh $3, $4, $5
    pextuh $3, $4, $5
    paddub $3, $4, $5
    psubub $3, $4, $5
    pextub $3, $4, $5
    qfsrv $3, $4, $5
    pmaddw $3, $4, $5
    psllvw $3, $5, $4
    psrlvw $3, $5, $4
    pmsubw $3, $4, $5
    pmfhi $3
    pmflo $3
    pinth $3, $4, $5
    pmultw $3, $4, $5
    pdivw $4, $5
    pcpyld $3, $4, $5
    pmaddh $3, $4, $5
    phmadh $3, $4, $5
    pand $3, $4, $5
    pxor $3, $4, $5
    pmsubh $3, $4, $5
    phmsbh $3, $4, $5
    pexeh $3, $5
    prevh $3, $5
    pmulth $3, $4, $5
    pdivbw $4, $5
    pexew $3, $5
    prot3w $3, $5
    pmadduw $3, $4, $5
    psravw $3, $5, $4
    pmthi $4
    pmtlo $4
    pinteh $3, $4, $5
    pmultuw $3, $4, $5
    pdivuw $4, $5
    pcpyud $3, $4, $5
    por $3, $4, $5
    pnor $3, $4, $5
    pexch $3, $5
    pcpyh $3, $5
    pexcw $3, $5
    pmfhl.lw $3
    pmfhl.uw $3
    pmfhl.slw $3
    pmfhl.lh $3
    pmfhl.sh $3
    pmthl.lw $4
    mfc0 $3, $12
    mtc0 $3, $12
    bc0f .
    bc0t .
    bc0fl .
    bc0tl .
    tlbr
    tlbwi
    tlbwr
    tlbp
    eret
    ei
    di
    mfc1 $3, $f4
    cfc1 $3, $31
    mtc1 $3, $f4
    ctc1 $3, $31
    add.s $f3, $f4, $f5
    sub.s $f3, $f4, $f5
    mul.s $f3, $f4, $f5
    div.s $f3, $f4, $f5
    sqrt.s $f3, $f5
    abs.s $f3, $f4
    mov.s $f3, $f4
    neg.s $f3, $f4
    rsqrt.s $f3, $f4, $f5
    adda.s $f4, $f5
    suba.s $f4, $f5
    mula.s $f4, $f5
    madd.s $f3, $f4, $f5
    msub.s $f3, $f4, $f5
    madda.s $f4, $f5
    msuba.s $f4, $f5
    cvt.w.s $f3, $f4
    max.s $f3, $f4, $f5
    min.s $f3, $f4, $f5
    c.f.s $f4, $f5
    c.eq.s $f4, $f5
    c.lt.s $f4, $f5
    c.le.s $f4, $f5
    cvt.s.w $f3, $f4
    lwc1 $f3, 0($4)
    swc1 $f3, 0($4)
    bc1f .
    bc1t .
    bc1fl .
    bc1tl .
    lqc2 $vf3, 0($4)
    sqc2 $vf3, 0($4)
    qmfc2 $3, $vf4
    cfc2 $3, $vi4
    qmtc2 $3, $vf4
    ctc2 $3, $vi4
    bc2f .
    bc2t .
    bc2fl .
    bc2tl .
