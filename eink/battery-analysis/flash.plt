set datafile separator ","
# The header line starts with "index"; "i" as a comment character skips it,
# and every data line starts with a digit.
set datafile commentschars "#i"

set xdata time
set timefmt "%s"
set format x "%m-%d\n%H:%M"
# set xtics rotate by -30 right
set title "Battery voltage"
set xlabel "Time (UTC)"
set ylabel "Volts"
# set yrange [4.01003:4.12879]
unset key
set bars 0
set grid

FILE = "/home/david/src/raspberry-pi-pico-w/eink/battery-analysis/flash7.csv"

plot FILE using 2:8:10:11 with yerrorbars, \
     FILE using 2:8:9 with yerrorbars 

