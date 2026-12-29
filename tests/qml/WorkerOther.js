WorkerScript.onMessage = function (m) { WorkerScript.sendMessage("second " + (typeof count) + " " + m.op) }
