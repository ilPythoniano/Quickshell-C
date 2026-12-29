import { times } from "WorkerPart.mjs"
WorkerScript.onMessage = m => WorkerScript.sendMessage("module " + times(m.n))
