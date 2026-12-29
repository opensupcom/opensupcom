-- One row that a file of tests/sim_scripts has recorded: 1 or 0, and its text.
return function(i)
    return gate.rows[i][1], gate.rows[i][2]
end
