#!/usr/bin/perl
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
# card-write.pl: writes a pattern to a range of a card and looks whether it is there. IT DESTROYS WHAT IS IN THE RANGE. In macOS on /dev/rdisk<n>, in Linux on /dev/mmcblk0, as root.
#   write <device> <first block> <blocks> <round> --yes-erase-these-blocks     fills the range in order, then four processes write at random places in random sizes, each in its own quarter. Says how fast
#   check <device> <first block> <blocks> <round>     reads the whole range and holds each block against what has to be in it. ONLY READS. It needs no file of the writer's: the same numbers come again
# Each block says its own number, the round, and which of the writes it is from: so a block in a wrong place, an old one and a half one are told apart. STEPS=<n>: writes of each process, 2000 if absent.
# Ends with one line, RIGHT or WRONG, and with 0 only if it is right.
use strict; use warnings; no warnings 'portable'; use Fcntl qw(O_RDONLY O_RDWR SEEK_SET); use Time::HiRes qw(time); use POSIX ();
$| = 1;
my ($what, $device, $first, $blocks, $round, $yes) = @ARGV; $what //= "";
my $known = ($what eq "write" && @ARGV == 6 && $yes eq "--yes-erase-these-blocks") || ($what eq "check" && @ARGV == 5);
die "card-write.pl write <device> <first block> <blocks> <round> --yes-erase-these-blocks | check <device> <first block> <blocks> <round>\n" unless $known && !grep { !/^\d+$/ } $first, $blocks, $round;
die "the range has to be 65536 blocks or more, and a multiple of 8192\n" if $blocks < 65536 || $blocks % 8192;
die "$device is not a whole card\n" unless $device =~ m{^/dev/(rdisk\d+|mmcblk\d+)$} || $ENV{CARD_WRITE_TEST};
my $steps = $ENV{STEPS} // 2000; my $piece = 2048; my $quarter = $blocks / 4;

# A block: its number, the round, and the number of its write (0: the filling), 16 times over, with a word that depends on all three and on the place within the block
sub content { my ($at, $count, $write) = @_; my $data = "";
    for my $block ($at .. $at + $count - 1) { my $word = ($block * 2654435761 + $round * 40503 + $write * 65599) % 4294967296; $data .= join "", map { pack("Q< V V Q< V V", $block, $round, $write, 0x5344544553543144, $word ^ ($_ * 0x01010101), $_) } 0 .. 15 }
    return $data }
# The writes of a process, always the same: (place, count)
sub plan { my $process = shift; my $x = ($round * 7919 + $process * 104729 + 1) % 4294967296; my $any = sub { $x = ($x * 69069 + 1) % 4294967296; int($x / 65536) };
    return sub { my $kind = $any->() % 8; my $count = 1 + $any->() % ($kind == 0 ? 2048 : $kind < 4 ? 256 : 16); $count = 8 * (1 + $count % 32) if $kind == 7; my $at = ($any->() * 65536 + $any->()) % ($quarter - $count + 1); return ($first + $process * $quarter + $at, $count) } }
my $card; sub at { my ($way, $block, $data) = @_; sysseek($card, $block * 512, SEEK_SET) // return 0; my $done = 0;
    while ($done < length $$data) { my $n = $way eq "w" ? syswrite($card, $$data, length($$data) - $done, $done) : die; return 0 unless $n; $done += $n } return 1 }
sub get { my ($block, $count) = @_; my $data = ""; sysseek($card, $block * 512, SEEK_SET) // return undef; while (length $data < $count * 512) { my $n = sysread($card, $data, $count * 512 - length $data, length $data); return undef unless $n } return $data }

if ($what eq "write") {
    sysopen($card, $device, O_RDWR) or die "$device cannot be opened for writing: $!\nWRONG\n"; binmode $card;
    my ($began, $bad) = (time, 0); for (my $at = 0; $at < $blocks; $at += $piece) { my $data = content($first + $at, $piece, 0); at("w", $first + $at, \$data) or do { print "writing in order fails at block ", $first + $at, ": $!\n"; $bad = 1; last } }
    my $took = time - $began; my @pids; $began = time;
    for my $process (0 .. 3) { my $pid = fork // die; push @pids, $pid; next if $pid; sysopen($card, $device, O_RDWR) or POSIX::_exit(2); my $next = plan($process);
        for my $n (1 .. $steps) { my ($at, $count) = $next->(); my $data = content($at, $count, $process * 1000000 + $n); at("w", $at, \$data) or do { print "process $process fails at block $at, write $n: $!\n"; POSIX::_exit(1) } } POSIX::_exit(0) }
    for (@pids) { waitpid($_, 0); $bad = 1 if $? }
    printf "in order %.1f MiB/s with the making of the pattern; %d writes at random in %.0f s\n", $blocks / 2048 / $took, 4 * $steps, time - $began; print $bad ? "WRONG\n" : "RIGHT: written. Now check\n"; exit $bad;
}
if ($^O eq "linux" && $< == 0 && open(my $f, ">", "/proc/sys/vm/drop_caches")) { print $f "3\n"; close $f }
sysopen($card, $device, O_RDONLY) or die "$device: $!\nWRONG\n"; binmode $card;
my $last = "\0" x (4 * $blocks); for my $process (0 .. 3) { my $next = plan($process); for my $n (1 .. $steps) { my ($at, $count) = $next->(); substr($last, 4 * ($at - $first), 4 * $count) = pack("V", $process * 1000000 + $n) x $count } }
my ($good, $wrong, %kinds) = (0, 0); my $began = time;
for (my $at = 0; $at < $blocks; $at += $piece) {
    my $data = get($first + $at, $piece); if (!defined $data) { $wrong += $piece; $kinds{"cannot be read"} += $piece; next }
    for (my $i = 0; $i < $piece;) {       # blocks of one write at once
        my $write = unpack("V", substr($last, 4 * ($at + $i), 4)); my $n = 1; $n++ while $i + $n < $piece && unpack("V", substr($last, 4 * ($at + $i + $n), 4)) == $write;
        my $want = content($first + $at + $i, $n, $write);
        if (substr($data, $i * 512, $n * 512) eq $want) { $good += $n } else { for my $k (0 .. $n - 1) { my $is = substr($data, ($i + $k) * 512, 512); if ($is eq substr($want, $k * 512, 512)) { $good++; next }
            $wrong++; my ($block, $r, $w) = unpack("Q< V V", $is); my $here = $first + $at + $i + $k;
            my $kind = substr($is, 16, 8) ne pack("Q<", 0x5344544553543144) ? "nothing of ours" : $block != $here ? "another block's" : $r != $round ? "an older round's" : $w != $write ? "an older write's" : "a broken one"; print "  block $here: $kind (block $block, round $r, write $w; it should be write $write)\n" if $wrong <= 12; $kinds{$kind}++ } }
        $i += $n }
}
printf "%d blocks right, %d wrong%s; read with %.1f MiB/s, checks included\n", $good, $wrong, join("", map { ", $kinds{$_} $_" } sort keys %kinds), $blocks / 2048 / (time - $began);
print $wrong || $good != $blocks ? "WRONG\n" : "RIGHT\n"; exit($wrong ? 1 : 0);
