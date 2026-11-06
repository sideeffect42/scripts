#!/usr/bin/perl64

use strict;
use warnings;

use Getopt::Std;
$Getopt::Std::STANDARD_HELP_VERSION = 1;
use IO::Uncompress::Gunzip;
use Time::Piece;

my $starttime;
my $endtime;
my $output;
my @files;

getopts 'f:t:o:', \my %opts;

$starttime = Time::Piece->strptime($opts{'f'}, '%Y-%m-%d %H:%M:%S') if $opts{'f'};
$endtime = Time::Piece->strptime($opts{'t'}, '%Y-%m-%d %H:%M:%S') if $opts{'t'};
if (defined $opts{'o'}) {
	open $output, '>', $opts{'o'};
} else {
	$output = *STDOUT;
}

@files = @ARGV;  # positional arguments

my $processed_header = 0;
my $select_timestamp = 0;
my $timestamp = 0;
my $last_timestamp = 0;
my $zzzz;

print $output "AAA,note,this file was merged using nmonslicer\n";

FILE: for my $nmon_file (@files) {
	my $fh = IO::Uncompress::Gunzip->new($nmon_file) or die "${IO::Uncompress::Gunzip::GunzipError}\n";

	my $file_header = sprintf "AAA,note,file %s starts here\n", $nmon_file;

	LINE: {
		# nmon file header
		HEADER: while (<$fh>) {
			last HEADER if /^ZZZZ,/;
			$file_header .= $_;
		}

		# time series
		do {{
			if (m/^ZZZZ,T[[:digit:]]{4},([[:digit:]:]{8}),([[:alnum:]-]*)$/) {
				$timestamp = Time::Piece->strptime("$2 $1", '%d-%b-%Y %H:%M:%S');
				$select_timestamp = ($timestamp > $last_timestamp);  # strictly monotonic
				$select_timestamp = 0 if defined $starttime && $timestamp < $starttime;
				$select_timestamp = 0 if defined $endtime && $timestamp > $endtime;

				if ($select_timestamp) {
					$last_timestamp = $timestamp;
					++$zzzz;

					unless ($processed_header) {
						print $output $file_header;
						$processed_header = 1;
					}
				}
			}

			# file trailer
			if (/,ending /) {
				if ((defined $endtime && $timestamp > $endtime) || $nmon_file eq $files[$#files]) {
					print $output $_ while <$fh>;
				}
				last LINE;
			}

			next unless $select_timestamp;

			if (m/\A([^,]*(?:,[^,]+)?),T[[:digit:]]{4},(.*)/s) {
				printf $output '%s,T%04d,%s', $1, $zzzz, $2;
			} else {
				print $output $_;
			}
		}} while (<$fh>);
	}

	close $fh;
	printf $output "AAA,note,ending file %s\n", $nmon_file;

	last FILE if defined $endtime && $timestamp > $endtime;
}

printf $output "AAA,snapshots,%d\n", $zzzz;
