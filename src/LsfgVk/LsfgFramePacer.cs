namespace LsfgVk;

/// <summary>The pacing decision for one presented base frame.</summary>
public readonly record struct LsfgFramePlan(int Generations, bool Warm);

/// <summary>Adaptive pacing shared by Vulkan integrations.</summary>
public sealed class LsfgFramePacer
{
    private const double IntervalSmoothing = 0.25;
    private const double MinimumBaseRate = 10.0;
    private const double BurstCadenceRatio = 3.0;
    private const double BurstTargetRatio = 2.0;
    private const double ProbeThroughputTolerance = 0.95;
    private const double ProbeBaseCollapseRatio = 0.70;
    private const double ProbeMarginalGain = 1.15;
    private const double TargetSatisfiedRatio = 0.95;
    private const double UnloadedBaseRetention = 0.75;
    private const double CreditEpsilon = 1e-4;
    private const int MaximumProbeFailures = 4;
    private static readonly TimeSpan StabilizationDuration = TimeSpan.FromSeconds(1);
    private static readonly TimeSpan ProbeDuration = TimeSpan.FromSeconds(1);
    private static readonly TimeSpan DeficitDuration = TimeSpan.FromSeconds(1);
    private static readonly TimeSpan ProbeStepDelay = TimeSpan.FromMilliseconds(250);

    private readonly Func<TimeSpan> _clock;
    private TimeSpan? _lastFrame;
    private TimeSpan? _stableUntil;
    private TimeSpan? _probeUntil;
    private TimeSpan? _nextProbe;
    private TimeSpan? _deficitSince;
    private double _smoothedInterval;
    private double _outputCredit;
    private double _probeBaseRate;
    private double _unloadedBaseRate;
    private int _issuedGenerations;
    private int _probePreviousLimit;
    private int _limit;
    private int _probeFailures;

    /// <summary>Creates a pacer whose clock is supplied by the consuming renderer.</summary>
    public LsfgFramePacer(Func<TimeSpan> clock)
    {
        _clock = clock ?? throw new ArgumentNullException(nameof(clock));
    }

    /// <summary>Plans generated outputs using measured base-frame cadence.</summary>
    public LsfgFramePlan Plan(int capacity, int configuredMaximum, double targetRate)
    {
        int ceiling = Math.Min(Math.Max(0, capacity), Math.Max(0, configuredMaximum));
        if (ceiling == 0)
        {
            Reset();
            return new(0, false);
        }

        TimeSpan now = _clock();
        int previousGenerations = _issuedGenerations;
        _issuedGenerations = 0;
        if (!_lastFrame.HasValue)
        {
            _lastFrame = now;
            return new(0, false);
        }

        double seconds = (now - _lastFrame.Value).TotalSeconds;
        _lastFrame = now;
        if (seconds <= 0)
        {
            Stabilize(now);
            return new(0, false);
        }

        if (_smoothedInterval > 0)
        {
            double burstThreshold = BurstCadenceRatio / _smoothedInterval;
            if (targetRate > 0)
            {
                burstThreshold = Math.Max(burstThreshold, targetRate * BurstTargetRatio);
            }
            if (1 / seconds > burstThreshold)
            {
                DeferEvaluations(seconds);
                _outputCredit = 0;
                return new(0, false);
            }
        }

        if (seconds > 1 / MinimumBaseRate)
        {
            Stabilize(now);
            return new(0, false);
        }

        _smoothedInterval = _smoothedInterval > 0
            ? _smoothedInterval + (seconds - _smoothedInterval) * IntervalSmoothing
            : seconds;
        if (previousGenerations == 0)
        {
            double measured = 1 / _smoothedInterval;
            _unloadedBaseRate = _unloadedBaseRate > 0
                ? _unloadedBaseRate + (measured - _unloadedBaseRate) * IntervalSmoothing
                : measured;
        }

        if (_stableUntil.HasValue)
        {
            if (now < _stableUntil.Value)
            {
                return new(0, false);
            }
            _stableUntil = null;
        }

        if (targetRate <= 0)
        {
            _limit = Math.Min(Math.Max(0, configuredMaximum), ceiling);
            _outputCredit = 0;
            _issuedGenerations = _limit;
            return new(_limit, _limit > 0);
        }

        UpdateLimit(now, 1 / _smoothedInterval, targetRate, ceiling);
        int allowed = Math.Min(_limit, ceiling);
        double desiredOutputs = _smoothedInterval * targetRate;
        if (allowed == 0 || desiredOutputs <= 1)
        {
            _outputCredit = 0;
            return new(0, false);
        }

        _outputCredit += desiredOutputs;
        int outputs = Math.Max(1, (int)Math.Floor(_outputCredit + CreditEpsilon));
        int generations = Math.Min(outputs - 1, allowed);
        _outputCredit -= generations + 1;
        if (_outputCredit < 0)
        {
            _outputCredit = 0;
        }
        else if (generations == allowed && _outputCredit >= 1)
        {
            _outputCredit %= 1;
        }
        _issuedGenerations = generations;
        return new(generations, true);
    }

    /// <summary>Clears cadence, probe, and output-credit state.</summary>
    public void Reset()
    {
        _lastFrame = null;
        _stableUntil = null;
        _probeUntil = null;
        _nextProbe = null;
        _deficitSince = null;
        _smoothedInterval = 0;
        _outputCredit = 0;
        _probeBaseRate = 0;
        _unloadedBaseRate = 0;
        _issuedGenerations = 0;
        _probePreviousLimit = 0;
        _limit = 0;
        _probeFailures = 0;
    }

    private void UpdateLimit(TimeSpan now, double baseRate, double targetRate, int ceiling)
    {
        _limit = Math.Min(_limit, ceiling);
        if (_probeUntil.HasValue)
        {
            if (now < _probeUntil.Value)
            {
                return;
            }
            _probeUntil = null;
            _outputCredit = 0;
            double previousOutput = Math.Min(targetRate, _probeBaseRate * (_probePreviousLimit + 1));
            double currentOutput = Math.Min(targetRate, baseRate * (_limit + 1));
            bool regressed = currentOutput < previousOutput * ProbeThroughputTolerance;
            bool collapsed = baseRate < _probeBaseRate * ProbeBaseCollapseRatio && currentOutput < previousOutput * ProbeMarginalGain;
            bool emulationSlowed = _unloadedBaseRate > 0 && baseRate < _unloadedBaseRate * UnloadedBaseRetention;
            if (regressed || collapsed || emulationSlowed)
            {
                _limit = _probePreviousLimit;
                _probeFailures = Math.Min(_probeFailures + 1, MaximumProbeFailures);
                _nextProbe = now + ProbeBackoff(_probeFailures);
                _deficitSince = null;
                return;
            }
            _probeFailures = 0;
            _nextProbe = now + ProbeStepDelay;
        }

        if (baseRate * (_limit + 1) >= targetRate * TargetSatisfiedRatio || _limit >= ceiling)
        {
            _deficitSince = null;
            return;
        }
        if (!_deficitSince.HasValue)
        {
            _deficitSince = now;
            return;
        }
        if (now - _deficitSince.Value < DeficitDuration || (_nextProbe.HasValue && now < _nextProbe.Value))
        {
            return;
        }
        _probePreviousLimit = _limit;
        _probeBaseRate = baseRate;
        _limit++;
        _probeUntil = now + ProbeDuration;
        _deficitSince = null;
        _outputCredit = 0;
    }

    private void DeferEvaluations(double seconds)
    {
        TimeSpan amount = TimeSpan.FromSeconds(seconds);
        Defer(ref _stableUntil, amount);
        Defer(ref _probeUntil, amount);
        Defer(ref _nextProbe, amount);
        _deficitSince = null;
    }

    private void Stabilize(TimeSpan now)
    {
        _stableUntil = now + StabilizationDuration;
        _probeUntil = null;
        _deficitSince = null;
        _smoothedInterval = 0;
        _outputCredit = 0;
    }

    private static void Defer(ref TimeSpan? deadline, TimeSpan amount)
    {
        if (deadline.HasValue)
        {
            deadline += amount;
        }
    }

    private static TimeSpan ProbeBackoff(int failures) => failures switch
    {
        1 => TimeSpan.FromSeconds(5),
        2 => TimeSpan.FromSeconds(15),
        3 => TimeSpan.FromSeconds(30),
        _ => TimeSpan.FromSeconds(60),
    };
}
