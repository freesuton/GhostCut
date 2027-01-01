.pragma library
.import "Mac.js" as Mac

function agentTint(agent,state) {
    if (state==="failed" || state==="partial") return "#ffa144"
    if (state==="stopped" || state==="cancelled") return "#969696"
    return Mac.agentColors[(agent||"").split(" ")[0]]||"#969696"
}
function agentSymbol(state) {
    return ({"completed":"✓","failed":"⚠","partial":"⚠","stopped":"■","cancelled":"■",
        "waiting":"◷","bound":"●"})[state]||"✦"
}
