# Source in a trusted Tcl interpreter. Only the pdf command is intended for aliasing.
package require Tcl 9.1
namespace eval ::tpdf::safe {
    variable directory [file dirname [file normalize [info script]]]
    variable executable [file normalize [info nameofexecutable]]
    # Relocatable Tcl distributions use a bin launcher to select their loader.
    if {[file tail [file dirname $executable]] eq "libexec"} {
        set launcher [file join [file dirname [file dirname $executable]] bin [file tail $executable]]
        if {[file executable $launcher]} {set executable $launcher}
        unset launcher
    }
}

proc ::tpdf::safe::pdf {args} {
    variable executable
    set operation [lindex $args 0]
    set count [llength $args]
    if {$operation in {from_text from_markdown} && $count == 2} {
        set mode $operation
    } elseif {$operation in {to_text metadata} && $count == 3 && [lindex $args 1] eq "-data"} {
        set mode [expr {$operation eq "to_text" ? "text" : "metadata"}]
    } elseif {$count == 4 && [lrange $args 0 2] eq {to_text -pages -data}} {
        set mode pages
    } else {
        throw {TPDF INVALID} "Expected pdf from_text, from_markdown, to_text ?-pages? -data or metadata -data with one value."
    }
    convert $executable $mode [lindex $args end]
}

proc ::tpdf::safe::check_size {size limit} {
    if {$size > $limit} {throw {TPDF LIMIT} "PDF conversion limit exceeded."}
}

# No document data on the command line. The guard supervises the native
# parser while the caller independently bounds both sides of the pipe.
proc ::tpdf::safe::exchange {executable mode bytes limit} {
    variable directory
    set worker [file join $directory worker.tcl]
    set deadline [expr {[::clock clicks -milliseconds] + 6000}]
    set channel [open [list | $executable $worker $mode 2>/dev/null] r+]
    try {
        fconfigure $channel -translation binary -blocking 0 -buffering none
        while {[set ready [read $channel 1]] eq {}} {
            if {[eof $channel] || [::clock clicks -milliseconds] >= $deadline} {error "PDF worker did not start"}
            after 1
        }
        if {$ready eq "B"} {throw {TPDF BUSY} "PDF workers are busy."}
        if {$ready ne "R"} {error "Invalid PDF worker"}
        # The supervised reader has a hard deadline and reads the entire input
        # before replying. Blocking writes avoid reentrant Tcl event processing.
        fconfigure $channel -blocking 1
        puts -nonewline $channel [binary format I [string length $bytes]]
        puts -nonewline $channel $bytes
        fconfigure $channel -blocking 0
        set expected 6
        set frame {}
        while {1} {
            if {[::clock clicks -milliseconds] >= $deadline} {error "PDF timeout"}
            append frame [read $channel [expr {$expected + 1 - [string length $frame]}]]
            if {![info exists status] && [string length $frame] >= 6} {
                binary scan $frame SuIu status size
                if {$size > $limit} {error "Oversized PDF reply"}
                incr expected $size
            }
            if {[string length $frame] > $expected} {error "Invalid PDF reply"}
            if {[eof $channel]} {break}
            after 1
        }
        if {![info exists status] || [string length $frame] != $expected} {error "Incomplete PDF reply"}
        fconfigure $channel -blocking 1
    } finally {
        close $channel
    }
    return [list $status [string range $frame 6 end]]
}

proc ::tpdf::safe::convert {executable mode value} {
    set writing [expr {$mode in {from_text from_markdown}}]
    if {$writing} {
        check_size [string length $value] 524288
        if {[catch {encoding convertto -profile strict utf-8 $value} bytes]} {
            throw {TPDF INVALID} "Invalid PDF source text."
        }
        check_size [string length $bytes] 524288
    } else {
        check_size [string length $value] 8388608
        if {[regexp {[^\u0000-\u00ff]} $value]} {throw {TPDF INVALID} "Expected PDF bytes."}
        set bytes [binary format a* $value]
    }
    try {
        lassign [exchange $executable $mode $bytes [expr {$writing ? 8388608 : 2097152}]] status result
        switch -exact -- $status {
            200 {}
            413 {throw {TPDF LIMIT} "PDF conversion limit exceeded."}
            422 {
                if {$result eq "partial"} {throw {TPDF INVALID} "Incomplete PDF text. Use -pages for details."}
                throw {TPDF INVALID} "Invalid or unsupported PDF input."
            }
            default {error "PDF worker failed"}
        }
        if {$writing} {
            if {[string range $result 0 4] ne "%PDF-"} {error "Invalid PDF reply"}
            return $result
        }
        set value [encoding convertfrom -profile strict utf-8 $result]
        if {$mode eq "pages"} {
            check_size [llength $value] 128
            set number 0
            set total 0
            foreach page $value {
                if {[lsort [dict keys $page]] ne {page status text warnings} ||
                    [dict get $page page] ne [incr number] ||
                    [dict get $page status] ni {ok no_text partial unsupported}} {error "Invalid PDF page"}
                llength [dict get $page warnings]
                check_size [incr total [string length [encoding convertto utf-8 [dict get $page text]]]] 1048576
            }
        } else {
            check_size [string length $result] 1048576
            if {$mode eq "metadata" && (![string is integer -strict [dict get $value pages]] ||
                [dict get $value pages] < 0 || [dict get $value pages] > 128 ||
                ![dict exists $value version])} {error "Invalid PDF metadata"}
        }
        return $value
    } trap {TPDF} {message options} {
        return -options $options $message
    } on error {} {
        throw {TPDF UNAVAILABLE} "PDF conversion is unavailable."
    }
}

package provide tpdf::safe 0.1.2
