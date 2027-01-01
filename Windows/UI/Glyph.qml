import QtQuick

Canvas {
    property string symbol
    property color ink
    onInkChanged: requestPaint()
    onSymbolChanged: requestPaint()
    onPaint: {
        const c=getContext("2d")
        c.reset()
        c.scale(width/20,height/20)
        c.strokeStyle=ink; c.fillStyle=ink; c.lineWidth=1.6
        c.lineCap="round"; c.lineJoin="round"
        function line(a,fill=false) {
            c.beginPath(); c.moveTo(a[0],a[1])
            for (let i=2;i<a.length;i+=2) c.lineTo(a[i],a[i+1])
            if (fill) c.fill(); else c.stroke()
        }
        function circle(x,y,r) { c.beginPath();c.arc(x,y,r,0,Math.PI*2);c.stroke() }
        switch (symbol) {
        case "people":
            circle(7,6,3);circle(15,7,2.4)
            c.beginPath();c.arc(7,17,5.8,Math.PI,Math.PI*2);c.closePath();c.stroke()
            c.beginPath();c.arc(15,16,4.3,Math.PI*1.4,Math.PI*2);c.lineTo(15,16);c.stroke()
            break
        case "select": line([3,2,16,10,10,11,14,17,11,18,8,12,4,16,3,2]);break
        case "cut": circle(5,14,3);circle(15,14,3);line([7,12,16,3]);line([13,12,4,3]);break
        case "selectBackward":
            line([3,6.5,14,6.5]);line([6.5,3,3,6.5,6.5,10])
            line([6.5,13.5,17.5,13.5]);line([10,10,6.5,13.5,10,17])
            break
        case "selectForward":
            line([6.5,6.5,17.5,6.5]);line([14,3,17.5,6.5,14,10])
            line([3,13.5,14,13.5]);line([10.5,10,14,13.5,10.5,17])
            break
        case "play":line([5,2,18,10,5,18],true);break
        case "pause":c.fillRect(4,3,4,14);c.fillRect(12,3,4,14);break
        case "prev":case "next":case "back":case "step":
            if (symbol==="prev" || symbol==="back"){c.translate(20,0);c.scale(-1,1)}
            if (symbol==="step" || symbol==="back") { c.fillRect(2,4,3,12);line([7,4,18,10,7,16],true) }
            else { c.fillRect(15,4,3,12);line([2,4,13,10,2,16],true) }
            break
        case "eye": c.beginPath();c.moveTo(1,10);c.bezierCurveTo(6,2,14,2,19,10);c.bezierCurveTo(14,18,6,18,1,10);c.stroke();circle(10,10,2.5);break
        case "lock":c.strokeRect(4,9,12,9);c.beginPath();c.arc(10,8,4,Math.PI,2*Math.PI);c.stroke();break
        case "import":line([10,1,10,13]);line([6,9,10,13,14,9]);line([3,12,3,17,17,17,17,12]);break
        case "folderAdd":
            line([2,5,2,16,18,16,18,7,10,7,8,5,2,5])
            line([10,9.5,10,13.5]);line([8,11.5,12,11.5])
            break
        case "flag":
            line([5,3,5,17]);line([5,3,16,3,13,7.5,16,12,5,12])
            break
        case "fit":line([2,10,18,10]);line([6,6,2,10,6,14]);line([14,6,18,10,14,14]);break
        case "full":line([3,8,3,3,8,3]);line([3,3,8,8]);line([12,17,17,17,17,12]);line([12,12,17,17]);break
        case "loop":line([3,9,3,6,16,6]);line([13,3,16,6,13,9]);line([17,11,17,14,4,14]);line([7,11,4,14,7,17]);break
        case "search":circle(8,8,5.5);line([12,12,17,17]);break
        case "sequence":c.strokeRect(2,3,13,10);c.fillStyle="#111111";c.fillRect(6,7,12,10);c.strokeRect(6,7,12,10);break
        case "film":c.strokeRect(1,3,18,14);line([5,3,5,17]);line([15,3,15,17]);line([1,10,19,10]);break
        }
    }
}
