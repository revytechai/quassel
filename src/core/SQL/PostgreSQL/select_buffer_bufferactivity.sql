SELECT COALESCE(SUM(t.type),0)
FROM
  (SELECT DISTINCT TYPE
   FROM backlog
   WHERE bufferid IN (SELECT bufferid FROM buffer WHERE bufferid = :bufferid AND userid = :userid)
     AND flags & 32 = 0
     AND flags & 1 = 0
     AND messageid > :lastseenmsgid) t;
