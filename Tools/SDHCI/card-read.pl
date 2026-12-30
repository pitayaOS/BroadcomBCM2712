#!/usr/bin/perl
# Copyright 2026 Alex Garcia
# SPDX-License-Identifier: Apache-2.0
# card-read.pl read <device> <file>: reads some 4,400 places of a card and writes the checksum of each into <file>. ONLY READS. The same script runs in Linux (/dev/mmcblk0) and in
#   macOS (/dev/rdisk<n>), with the Perl that both have, as root. Four processes at once, as macOS reads. Some two minutes at 22 MiB/s. Says how fast it was, reading 256 MiB in order.
# card-read.pl compare <Linux before> <macOS> <Linux after>: a place counts if Linux found the same before and after macOS: a Linux that lives on this card changes some. Of those each has to be
#   the same in macOS. Left out: the first block of each FAT partition and its copy, in which a system notes that the partition is in use, and takes it back when it ends. Ends with one line, RIGHT or WRONG, and with 0 only if it is right.
use strict; use warnings; use Fcntl qw(O_RDONLY SEEK_SET SEEK_END); use Compress::Zlib (); use Time::HiRes qw(time); use POSIX ();
$| = 1;
my ($what, @args) = @ARGV; $what //= "";

if ($what eq "compare" && @args == 3) {
    my %fat; my @sums = map { my %s; open(my $f, "<", $_) or die "$_: $!\n"; while (<$f>) { $s{$1} = $2 if /^(\d+ \d+) ([0-9a-f]{8})$/; $s{blocks} = $1 if /^blocks (\d+)$/; $fat{$1} = 1 if /^fat (\d+)$/ } \%s } @args;
    my ($before, $mac, $after) = @sums; my ($same, $changed, $wrong, $missing) = (0, 0, 0, 0); my @first;
    die "WRONG: not the same size: " . join(", ", map { $_->{blocks} // "none" } @sums) . "\n" unless ($before->{blocks} // 0) == ($mac->{blocks} // 1) && $before->{blocks} == ($after->{blocks} // 1);
    my $marks = 0;
    for my $place (sort { (split / /, $a)[0] <=> (split / /, $b)[0] } grep { $_ ne "blocks" } keys %$before) {
        my ($at, $count) = split / /, $place; if (grep { $_ >= $at && $_ < $at + $count } keys %fat) { $marks++; next }
        if (($after->{$place} // "") ne $before->{$place}) { $changed++; next }
        if (!defined $mac->{$place}) { $missing++; next }
        if ($mac->{$place} eq $before->{$place}) { $same++ } else { $wrong++; push @first, $place if @first < 8 }
    }
    my $good = !$wrong && !$missing && $same > 3000;
    print "$same places the same, $wrong wrong, $missing not read by macOS, $changed changed by Linux itself, $marks left out for the mark of a FAT partition\n", map { "  wrong at block and count $_\n" } @first;
    print $good ? "RIGHT\n" : "WRONG\n"; exit($good ? 0 : 1);
}
die "card-read.pl read <device> <file> | compare <before> <macOS> <after>\n" unless $what eq "read" && @args == 2;
my ($device, $file) = @args;
if ($^O eq "linux" && $< == 0) { system("sync"); if (open(my $f, ">", "/proc/sys/vm/drop_caches")) { print $f "3\n"; close $f } }     # from the card, and not from Linux's memory

# How many blocks: macOS's raw devices do not seek to their end, so the last one that can be read is looked for
sysopen(my $card, $device, O_RDONLY) or die "$device: $!\n"; binmode $card;
sub block { my ($at, $count) = @_; my $data = ""; sysseek($card, $at * 512, SEEK_SET) // return undef; while (length $data < $count * 512) { my $got = sysread($card, $data, $count * 512 - length $data, length $data); return undef unless $got } return $data }
my ($low, $high) = (0, 1); die "$device cannot be read: $!\n" unless defined block(0, 1);
$high *= 2 while $high < 2**33 && defined block($high, 1);
$low = int($high / 2); while ($high - $low > 1) { my $middle = int(($low + $high) / 2); if (defined block($middle, 1)) { $low = $middle } else { $high = $middle } }
my $blocks = $low + 1;

# The places: all over the card in sizes from 512 bytes to 1.3 MiB; the beginning, the end, and both sides of each power of two, where a number that is cut off would show
my $x = 20261229; my $any = sub { $x = ($x * 69069 + 1) % 4294967296; int($x / 65536) }; my $large = sub { $any->() * 65536 + $any->() };
my @places;
for my $n (1 .. 4000) { my $kind = $any->() % 8; my $count = 1 + $any->() % ($kind == 0 ? 2600 : $kind < 4 ? 256 : 16); push @places, [$large->() % ($blocks - $count + 1), $count] }
push @places, [$_ * 2048, 2048] for 0 .. 255;
push @places, [$blocks - 2048 * $_, 2048] for 1 .. 64;
for my $bit (11 .. 32) { my $at = 2 ** $bit; for my $count (1, 8, 64) { push @places, [$at - $count, 2 * $count] if $at + $count <= $blocks } }
my %seen; @places = grep { !$seen{"$_->[0] $_->[1]"}++ } @places;

my ($began, $bad) = (time, 0); my @pids;
for my $process (0 .. 3) {
    my $pid = fork // die "fork: $!\n"; push @pids, $pid; next if $pid;
    sysopen($card, $device, O_RDONLY) or POSIX::_exit(2); open(my $out, ">", "$file.$process") or POSIX::_exit(3); my $failed = 0;
    for (my $n = $process; $n < @places; $n += 4) {
        my ($at, $count) = @{$places[$n]}; my $data = block($at, $count);
        if (defined $data) { printf $out "%d %d %08x\n", $at, $count, Compress::Zlib::crc32($data) } else { print $out "$at $count FAILED\n"; $failed = 1 }
    }
    close $out; POSIX::_exit($failed);
}
for (@pids) { waitpid($_, 0); $bad++ if $? }
my $took = time - $began;
open(my $all, ">", $file) or die "$file: $!\n"; print $all "blocks $blocks\n"; my $read = 0;
my $first = block(0, 1); for my $n (0 .. 3) { my ($type, $start) = unpack("x4 C x3 V", substr($first, 446 + 16 * $n, 16)); print $all "fat $start\n", "fat ", $start + 6, "\n" if $start && grep { $_ == $type } 0x01, 0x04, 0x06, 0x0b, 0x0c, 0x0e }
for (0 .. 3) { open(my $f, "<", "$file.$_") or die; while (my $line = <$f>) { print $all $line; $read++ if $line !~ /FAILED/ } close $f; unlink "$file.$_" }
close $all;
my $at = int($blocks / 2) - int($blocks / 2) % 2048; $began = time; my $whole = 0; for (0 .. 255) { $whole++ if defined block($at + $_ * 2048, 2048) }
printf "%d blocks of 512 bytes, %d of %d places read in %.0f s, %d processes with failures; in order %.1f MiB/s\n", $blocks, $read, scalar @places, $took, $bad, $whole / (time - $began);
exit($bad || $whole != 256 ? 1 : 0);
