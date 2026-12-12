#!/bin/bash

lo=${LO-0}
hi=${HI-37}
nx=${NX-1001}
mcu=${MCU-atmega128}
CC=${CC-avr-gcc}
func=${FUNC-fp64_sin}

[[ ! -z "$DIM" ]] && dim=DIM=$DIM

make_plot ()
{
    fun=$1
    out=$2
    shift
    shift

    #cookie="cookie.c -Wl,--wrap,fp64_sin -Wl,--wrap,fp64_cos"
    #cookie="-include cookie.h"

    arch=$($CC --print-multi-directory -mmcu=$mcu)

    fp64lib="-L$HOME/gnu/source/fp64lib -lfp64-$arch"

    make plot.svg LO=$lo HI=$hi ARGS="${ARGS} $cookie $* $fp64lib" CC=$CC MCU=$mcu $dim NX=$nx FUNC=$fun OUT=$out
}

set -x
set -e

fun1=$func
fun2=fp64_cospi

make_plot $func rel ; mv plot.svg plot1-rel.svg
make_plot $func fun ; mv plot.svg plot1-fun.svg
make_plot $func cyc ; mv plot.svg plot1-cyc.svg

if [[ ! -z "$FUNC2" ]]; then
    lo=${LO2-$lo}
    hi=${HI2-$hi}
    make_plot $FUNC2 fun ; mv plot.svg plot2-fun.svg
    make_plot $FUNC2 rel ; mv plot.svg plot2-rel.svg
    make_plot $FUNC2 cyc ; mv plot.svg plot2-cyc.svg
fi

