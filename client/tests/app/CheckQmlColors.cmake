cmake_minimum_required(VERSION 3.24)

# Fails when QML outside Theme.qml spells out a colour. Every colour comes from
# a Theme token, so a restyle cannot miss a hard-coded one and a new control
# cannot drift from the palette. "transparent" is not a colour choice and stays
# allowed.
#
#   cmake -DQML_DIR=<client/qml> -P CheckQmlColors.cmake

if(NOT QML_DIR)
    message(FATAL_ERROR "QML_DIR is not set")
endif()

# The SVG colour keywords QML accepts as colour strings.
set(named_colors
    aliceblue antiquewhite aqua aquamarine azure beige bisque black
    blanchedalmond blue blueviolet brown burlywood cadetblue chartreuse
    chocolate coral cornflowerblue cornsilk crimson cyan darkblue darkcyan
    darkgoldenrod darkgray darkgreen darkgrey darkkhaki darkmagenta
    darkolivegreen darkorange darkorchid darkred darksalmon darkseagreen
    darkslateblue darkslategray darkslategrey darkturquoise darkviolet
    deeppink deepskyblue dimgray dimgrey dodgerblue firebrick floralwhite
    forestgreen fuchsia gainsboro ghostwhite gold goldenrod gray grey green
    greenyellow honeydew hotpink indianred indigo ivory khaki lavender
    lavenderblush lawngreen lemonchiffon lightblue lightcoral lightcyan
    lightgoldenrodyellow lightgray lightgreen lightgrey lightpink lightsalmon
    lightseagreen lightskyblue lightslategray lightslategrey lightsteelblue
    lightyellow lime limegreen linen magenta maroon mediumaquamarine
    mediumblue mediumorchid mediumpurple mediumseagreen mediumslateblue
    mediumspringgreen mediumturquoise mediumvioletred midnightblue mintcream
    mistyrose moccasin navajowhite navy oldlace olive olivedrab orange
    orangered orchid palegoldenrod palegreen paleturquoise palevioletred
    papayawhip peachpuff peru pink plum powderblue purple red rosybrown
    royalblue saddlebrown salmon sandybrown seagreen seashell sienna silver
    skyblue slateblue slategray slategrey snow springgreen steelblue tan teal
    thistle tomato turquoise violet wheat white whitesmoke yellow yellowgreen)
list(JOIN named_colors "|" named_alternatives)

# Matched against the lower-cased code with // comments removed.
set(patterns
    "[\"']#[0-9a-f]+[\"']"
    "[\"'](rgb|rgba|hsl|hsla)\\("
    "qt\\.(rgba|hsla|hsva)\\("
    "[\"'](${named_alternatives})[\"']")

file(GLOB_RECURSE qml_files "${QML_DIR}/*.qml")
set(violations 0)
foreach(file IN LISTS qml_files)
    get_filename_component(name "${file}" NAME)
    if(name STREQUAL "Theme.qml")
        continue()
    endif()
    file(RELATIVE_PATH shown "${QML_DIR}" "${file}")
    file(READ "${file}" content)
    # Removing comments keeps the newlines, so line numbers still hold.
    string(REGEX REPLACE "//[^\n]*" "" code "${content}")
    string(TOLOWER "${code}" code)
    foreach(pattern IN LISTS patterns)
        set(rest "${code}")
        set(consumed 0)
        while(TRUE)
            string(REGEX MATCH "${pattern}" hit "${rest}")
            if(hit STREQUAL "")
                break()
            endif()
            string(FIND "${rest}" "${hit}" at)
            math(EXPR at_in_code "${consumed} + ${at}")
            string(SUBSTRING "${code}" 0 ${at_in_code} before)
            string(REGEX MATCHALL "\n" newlines "${before}")
            list(LENGTH newlines line)
            math(EXPR line "${line} + 1")
            message(SEND_ERROR "${shown}:${line}: colour ${hit} is not from Theme")
            math(EXPR violations "${violations} + 1")
            string(LENGTH "${hit}" hit_length)
            math(EXPR skip "${at} + ${hit_length}")
            string(SUBSTRING "${rest}" ${skip} -1 rest)
            math(EXPR consumed "${consumed} + ${skip}")
        endwhile()
    endforeach()
endforeach()

if(violations GREATER 0)
    message(FATAL_ERROR "${violations} colour(s) spelled out in QML; add or reuse a Theme token")
endif()
list(LENGTH qml_files checked)
message(STATUS "${checked} QML files take their colours from Theme")
