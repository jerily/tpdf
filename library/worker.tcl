# One operation per process. Load only from the caller's trusted runtime.
namespace eval ::tpdf::worker {}

proc ::tpdf::worker::check_pages {bytes} {
    set info [::tpdf::pdf metadata -data $bytes]
    if {[dict get $info pages] > 128} {throw {TPDF LIMIT} {}}
    return $info
}

proc ::tpdf::worker::convert {operation bytes} {
    if {$operation in {from_text from_markdown}} {
        set text [encoding convertfrom -profile strict utf-8 $bytes]
        set result [::tpdf::pdf $operation $text]
        if {[string length $result] > 8388608} {throw {TPDF LIMIT} {}}
        check_pages $result
        return $result
    }
    set info [check_pages $bytes]
    switch -exact -- $operation {
        metadata {set result $info}
        text {set result [::tpdf::pdf to_text -data $bytes]}
        pages {set result [::tpdf::pdf to_text -pages -data $bytes]}
        default {throw {TPDF INVALID} {}}
    }
    set data [encoding convertto utf-8 $result]
    if {[string length $data] > 2097152} {throw {TPDF LIMIT} {}}
    return $data
}

proc ::tpdf::worker::run {operation} {
    fconfigure stdin -translation binary
    fconfigure stdout -translation binary -buffering none
    # Signal readiness only after the guard has installed all restrictions.
    puts -nonewline stdout R
    if {[binary scan [read stdin 4] Iu size] != 1 || $size > 8388608} {exit 1}
    set bytes [read stdin $size]
    if {[string length $bytes] != $size} {exit 1}
    set status 200
    try {
        set result [convert $operation $bytes]
    } trap {TPDF LIMIT} {} {
        set status 413
        set result {}
    } trap {TPDF PARTIAL} {} {
        set status 422
        set result partial
    } trap {TPDF IO} {} {
        set status 503
        set result {}
    } trap {TPDF} {} {
        set status 422
        set result {}
    }
    puts -nonewline stdout [binary format SI $status [string length $result]]
    puts -nonewline stdout $result
}

try {
    foreach key [array names ::env] {unset ::env($key)}
    set ::env(TMPDIR) .
    load [file join [file dirname [info script]] tpdf[info sharedlibextension]] Tpdfworker
    ::tpdf::worker::run [lindex $argv 0]
} on error {} {
    exit 1
}
