usb16x16-dsp 1
preset pinned strips vector
rate 48000
channels 16
internal 2
maxdelay 480
expand 2
0 0 0.125
1 1 -0.5
branch 1
1 2
1 0 0 0 0
0.5 0.25 0 -0.1 0.01
assign 2
0 0 1
3 1 0
output 16
0 48 0.5 1
1 0 0 0 0
1 0 1 0
2 0 1 0
3 0 1 0
4 0 1 0
5 0 1 0
6 0 1 0
7 0 1 0
8 0 1 0
9 0 1 0
10 0 1 0
11 0 1 0
12 0 1 0
13 0 1 0
14 0 1 0
15 0 1 0
strips 1
count 2
strip usb monitor 2
ch 0 1
bypass 0
gate 1 expander peak -40 4 40 1 50 150
eq 1
0.9926026658962417 -1.9852053317924833 0.9926026658962417 -1.9851506153003714 0.9852600482845951
1 0 0 0 0
1 0 0 0 0
1 0 0 0 0
comp 1 rms -18 4 6 10 100 2
strip console print 6
ch 0 1 2 3 4 5
bypass 1
gate 0 gate peak -50 4 60 0.5 20 100
eq 0
1 0 0 0 0
1 0 0 0 0
1 0 0 0 0
1 0 0 0 0
comp 1 peak -14 3 4 5 80 0
monitor 2
inputs usb 16 net 16 ext 2
sets 3
set mains speakers
set near speakers
set phones headphones
outs 4
out 0 speaker 0
out 3 sub 0 1
out 5 speaker 1
out 14 speaker 2
label 0 Left  main
label 3 Sub
sources 3
source usb usb 2 2
0 32 1
1 33 1
source console net 6 6
0 16 0.5
1 17 0.5
2 18 0.5
3 19 0.5
4 20 0.5
5 21 0.5
source talk net 1 2
0 30 0.7071067811865476
1 30 0.7071067811865476
srclabel usb Computer Stereo
srclabel console Console 5.1
srclabel talk Talkback
offers 6
0 0
0 1
1 0
1 1
2 0
2 2
expandsets 2
0
2
folds 3
fold 0 stereo 2
0 0 1
0 2 0.7071067811865476
fold 0 off 1
0 0 0
fold 1 off 1
0 0 0
end
