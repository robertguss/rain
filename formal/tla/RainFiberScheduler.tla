---- MODULE RainFiberScheduler ----
EXTENDS Naturals, FiniteSets, Sequences

CONSTANTS Workers, Waiters, Writer, MaxVersion

VARIABLES stealQ, state, home, snapshot, version, doorbell, idle, cownDirty, wstate, parent, pending

vars == <<stealQ, state, home, snapshot, version, doorbell, idle, cownDirty, wstate, parent, pending>>

Fibers == Waiters \cup {Writer}
States == {"new", "queued", "running", "arming", "parked", "ready",
           "notifying", "notified", "completed"}
OnWorker == {"running", "arming", "notifying", "notified"}

Active == {f \in Fibers : state[f] \notin {"new", "completed"}}
Running(w) == {f \in Fibers : home[f] = w /\ state[f] \in OnWorker}
ReadyOn(w) == {f \in Fibers : home[f] = w /\ state[f] = "ready"}
HasCownWaiter(w) == \E f \in Waiters : home[f] = w /\ state[f] \in {"arming", "parked"}
QueueSet(w) == {stealQ[w][i] : i \in 1..Len(stealQ[w])}
AllQueued == UNION {QueueSet(w) : w \in Workers}
TotalQueued == Cardinality(AllQueued)

Init ==
    /\ stealQ = [w \in Workers |-> <<>>]
    /\ state = [f \in Fibers |-> "new"]
    /\ home = [f \in Fibers |-> 0]
    /\ snapshot = [f \in Waiters |-> 0]
    /\ version = 0
    /\ doorbell = [w \in Workers |-> FALSE]
    /\ idle = [w \in Workers |-> FALSE]
    /\ cownDirty = [w \in Workers |-> FALSE]
    /\ wstate = [w \in Workers |-> "active"]
    /\ parent = "spawning"
    /\ pending = 0

Spawn(f) ==
    /\ parent = "spawning"
    /\ state[f] = "new"
    /\ stealQ' = [stealQ EXCEPT ![1] = Append(@, f)]
    /\ state' = [state EXCEPT ![f] = "queued"]
    /\ pending' = pending + 1
    /\ IF idle[1] THEN
           /\ idle' = [idle EXCEPT ![1] = FALSE]
           /\ doorbell' = [doorbell EXCEPT ![1] = TRUE]
       ELSE IF \E w \in Workers : idle[w] THEN
           LET target == CHOOSE w \in Workers : idle[w] IN
               /\ idle' = [idle EXCEPT ![target] = FALSE]
               /\ doorbell' = [doorbell EXCEPT ![target] = TRUE]
       ELSE
           /\ UNCHANGED <<idle, doorbell>>
    /\ UNCHANGED <<home, snapshot, version, cownDirty, wstate, parent>>

PopLocal(w) ==
    /\ wstate[w] = "active"
    /\ Running(w) = {}
    /\ ReadyOn(w) = {}
    /\ stealQ[w] # <<>>
    /\ LET f == Head(stealQ[w]) IN
        /\ state' = [state EXCEPT ![f] = "running"]
        /\ home' = [home EXCEPT ![f] = w]
    /\ stealQ' = [stealQ EXCEPT ![w] = Tail(@)]
    /\ UNCHANGED <<snapshot, version, doorbell, idle, cownDirty, wstate, parent, pending>>

Steal(w, v) ==
    /\ w # v
    /\ wstate[w] = "active"
    /\ Running(w) = {}
    /\ ReadyOn(w) = {}
    /\ stealQ[w] = <<>>
    /\ stealQ[v] # <<>>
    /\ LET f == Head(stealQ[v]) IN
        /\ state' = [state EXCEPT ![f] = "running"]
        /\ home' = [home EXCEPT ![f] = w]
    /\ stealQ' = [stealQ EXCEPT ![v] = Tail(@)]
    /\ IF Len(stealQ[v]) > 1 /\ \E u \in Workers : idle[u] THEN
           LET target == CHOOSE u \in Workers : idle[u] IN
               /\ idle' = [idle EXCEPT ![target] = FALSE]
               /\ doorbell' = [doorbell EXCEPT ![target] = TRUE]
       ELSE
           /\ UNCHANGED <<idle, doorbell>>
    /\ UNCHANGED <<snapshot, version, cownDirty, wstate, parent, pending>>

CheckEmpty(w) ==
    /\ wstate[w] = "active"
    /\ Running(w) = {}
    /\ ReadyOn(w) = {}
    /\ AllQueued = {}
    /\ ~cownDirty[w]
    /\ wstate' = [wstate EXCEPT ![w] = "will_idle"]
    /\ UNCHANGED <<stealQ, state, home, snapshot, version, doorbell, idle, cownDirty, parent, pending>>

EnterIdle(w) ==
    /\ wstate[w] = "will_idle"
    /\ idle' = [idle EXCEPT ![w] = TRUE]
    /\ wstate' = [wstate EXCEPT ![w] = "entering_idle"]
    /\ UNCHANGED <<stealQ, state, home, snapshot, version, doorbell, cownDirty, parent, pending>>

CheckIdleOrSleep(w) ==
    /\ wstate[w] = "entering_idle"
    /\ IF TotalQueued > 0 \/ cownDirty[w] THEN
           /\ idle' = [idle EXCEPT ![w] = FALSE]
           /\ wstate' = [wstate EXCEPT ![w] = "active"]
       ELSE
           /\ UNCHANGED idle
           /\ wstate' = [wstate EXCEPT ![w] = "sleeping"]
    /\ UNCHANGED <<stealQ, state, home, snapshot, version, doorbell, cownDirty, parent, pending>>

ArmRetry(f) ==
    /\ state[f] = "running"
    /\ version < MaxVersion
    /\ snapshot' = [snapshot EXCEPT ![f] = version]
    /\ state' = [state EXCEPT ![f] = "arming"]
    /\ UNCHANGED <<stealQ, home, version, doorbell, idle, cownDirty, wstate, parent, pending>>

Park(f) ==
    /\ state[f] = "arming"
    /\ state' = [state EXCEPT ![f] = IF version = snapshot[f] THEN "parked" ELSE "running"]
    /\ UNCHANGED <<stealQ, home, snapshot, version, doorbell, idle, cownDirty, wstate, parent, pending>>

Publish ==
    /\ state[Writer] = "running"
    /\ version < MaxVersion
    /\ version' = version + 1
    /\ state' = [state EXCEPT ![Writer] = "notifying"]
    /\ UNCHANGED <<stealQ, home, snapshot, doorbell, idle, cownDirty, wstate, parent, pending>>

NotifyCowns ==
    /\ state[Writer] = "notifying"
    /\ cownDirty' = [w \in Workers |-> IF HasCownWaiter(w) THEN TRUE ELSE cownDirty[w]]
    /\ doorbell' = [w \in Workers |-> IF HasCownWaiter(w) THEN TRUE ELSE doorbell[w]]
    /\ state' = [state EXCEPT ![Writer] = IF version < MaxVersion THEN "running" ELSE "notified"]
    /\ UNCHANGED <<stealQ, home, snapshot, version, idle, wstate, parent, pending>>

DrainDoorbell(w) ==
    /\ doorbell[w]
    /\ wstate[w] \in {"active", "sleeping"}
    /\ Running(w) = {}
    /\ doorbell' = [doorbell EXCEPT ![w] = FALSE]
    /\ idle' = [idle EXCEPT ![w] = FALSE]
    /\ wstate' = [wstate EXCEPT ![w] = "rechecking"]
    /\ UNCHANGED <<stealQ, state, home, snapshot, version, cownDirty, parent, pending>>

CheckCownDirty(w) ==
    /\ cownDirty[w]
    /\ wstate[w] = "active"
    /\ Running(w) = {}
    /\ wstate' = [wstate EXCEPT ![w] = "rechecking"]
    /\ UNCHANGED <<stealQ, state, home, snapshot, version, doorbell, idle, cownDirty, parent, pending>>

RecheckWaiters(w) ==
    /\ wstate[w] = "rechecking"
    /\ Running(w) = {}
    /\ cownDirty' = [cownDirty EXCEPT ![w] = FALSE]
    /\ wstate' = [wstate EXCEPT ![w] = "active"]
    /\ state' = [f \in Fibers |->
        IF f \in Waiters /\ home[f] = w /\ state[f] = "parked"
        THEN IF version # snapshot[f] THEN "ready" ELSE state[f]
        ELSE state[f]]
    /\ UNCHANGED <<stealQ, home, snapshot, version, doorbell, idle, parent, pending>>

Resume(w, f) ==
    /\ state[f] = "ready"
    /\ home[f] = w
    /\ wstate[w] = "active"
    /\ Running(w) = {}
    /\ state' = [state EXCEPT ![f] = "running"]
    /\ UNCHANGED <<stealQ, home, snapshot, version, doorbell, idle, cownDirty, wstate, parent, pending>>

Finish(f) ==
    /\ IF f = Writer THEN state[f] = "notified" ELSE state[f] = "running" /\ version = MaxVersion
    /\ state' = [state EXCEPT ![f] = "completed"]
    /\ pending' = pending - 1
    /\ parent' = IF parent = "waiting" /\ pending = 1 THEN "checking" ELSE parent
    /\ UNCHANGED <<stealQ, home, snapshot, version, doorbell, idle, cownDirty, wstate>>

BeginJoin ==
    /\ parent = "spawning"
    /\ (state[Writer] # "new" \/ \A f \in Waiters : state[f] = "new")
    /\ parent' = "checking"
    /\ UNCHANGED <<stealQ, state, home, snapshot, version, doorbell, idle, cownDirty, wstate, pending>>

CheckJoin ==
    /\ parent = "checking"
    /\ parent' = IF pending = 0 THEN "joined" ELSE "waiting"
    /\ UNCHANGED <<stealQ, state, home, snapshot, version, doorbell, idle, cownDirty, wstate, pending>>

Exit ==
    /\ parent = "joined"
    /\ parent' = "exited"
    /\ UNCHANGED <<stealQ, state, home, snapshot, version, doorbell, idle, cownDirty, wstate, pending>>

Done == parent = "exited"

Next ==
    \/ \E f \in Fibers : Spawn(f) \/ Finish(f)
    \/ \E w \in Workers :
        \/ PopLocal(w)
        \/ \E v \in Workers : Steal(w, v)
        \/ CheckEmpty(w)
        \/ EnterIdle(w)
        \/ CheckIdleOrSleep(w)
        \/ DrainDoorbell(w)
        \/ CheckCownDirty(w)
        \/ RecheckWaiters(w)
        \/ \E f \in Fibers : Resume(w, f)
    \/ \E f \in Waiters : ArmRetry(f) \/ Park(f)
    \/ Publish
    \/ NotifyCowns
    \/ BeginJoin
    \/ CheckJoin
    \/ Exit
    \/ Done /\ UNCHANGED vars

Spec == Init /\ [][Next]_vars /\ WF_vars(Next)

TypeOK ==
    /\ state \in [Fibers -> States]
    /\ home \in [Fibers -> Workers \cup {0}]
    /\ snapshot \in [Waiters -> 0..MaxVersion]
    /\ version \in 0..MaxVersion
    /\ doorbell \in [Workers -> BOOLEAN]
    /\ idle \in [Workers -> BOOLEAN]
    /\ cownDirty \in [Workers -> BOOLEAN]
    /\ wstate \in [Workers -> {"active", "will_idle", "entering_idle", "sleeping", "rechecking"}]
    /\ parent \in {"spawning", "checking", "waiting", "joined", "exited"}
    /\ pending \in 0..Cardinality(Fibers)
    /\ AllQueued \subseteq Fibers

QueueAndWorkers ==
    /\ AllQueued = {f \in Fibers : state[f] = "queued"}
    /\ \A w \in Workers : Cardinality(QueueSet(w)) = Len(stealQ[w])
    /\ \A w, v \in Workers : w # v => QueueSet(w) \cap QueueSet(v) = {}
    /\ \A w \in Workers : Cardinality(Running(w)) <= 1
    /\ \A f \in Fibers : (home[f] = 0) = (state[f] \in {"new", "queued"})

NoLostWake ==
    /\ \A f \in Waiters :
        (state[f] = "parked" /\ version # snapshot[f]) =>
            doorbell[home[f]] \/ cownDirty[home[f]] \/
            wstate[home[f]] = "rechecking" \/ state[Writer] = "notifying"
    /\ (TotalQueued > 0 /\ \A w \in Workers : wstate[w] = "sleeping") =>
            \E w \in Workers : doorbell[w]
    /\ parent = "waiting" => pending > 0

NoOrphans ==
    /\ pending = Cardinality(Active)
    /\ parent \in {"joined", "exited"} => \A f \in Fibers : state[f] \in {"new", "completed"}

EventuallyExit == <>Done

====
