package require tpdf
proc readFile {name mode} {
    set f [open $name $mode]
    try {read $f} finally {close $f}
}
proc normalize {line} {
    regsub -all {\s+} [string trim $line] { }
}
set expected [readFile [file join [file dirname [info script]] cases.txt] r]
set total 0
set failed 0
set count 0
foreach row [split $expected "\n"] {
    if {$row eq ""} continue
    if {[string index $row 0] eq "#"} {
        if {$count} {
            puts "$name $hits/10"
            if {$hits<9} {set failed 1}
        }
        set name [lindex $row 1]
        set path [file join [lindex $argv 0] $name.pdf]
        set pages [::tpdf::pdf to_text -pages $path]
        if {[llength $pages]!=2 || $pages ne [::tpdf::pdf to_text -pages -data [readFile $path rb]]} {
            error "Page count or byte mismatch in $name"
        }
        set count 0
        set hits 0
        continue
    }
    set p [expr {$count/5}]
    set page [lindex $pages $p]
    set passage [string map [list " | " " "] $row]
    set lines [lmap line [split [dict get $page text] "\n"] {normalize $line}]
    if {[dict get $page status] eq "ok" && [dict get $page page]==$p+1 && $passage in $lines} {
        incr total
        incr hits
    } else {
        puts "Miss in $name page [expr {$p+1}] for $passage"
        puts "Actual $page"
    }
    incr count
}
puts "$name $hits/10"
puts "Recovered $total/100"
exit [expr {$failed || $hits<9 || $total<95}]
