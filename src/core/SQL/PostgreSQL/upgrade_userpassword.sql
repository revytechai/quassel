UPDATE quasseluser
SET password = :password, hashversion = :hashversion
WHERE userid = :userid AND hashversion = :oldversion AND password = :oldhash
